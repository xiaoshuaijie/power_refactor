#include "remote_app.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "driver/gpio.h"
#include "esp32_nvs_flash_database.hpp"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_gpio.hpp"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_timebase.hpp"
#include "esp_watchdog.hpp"
#include "esp_wifi.h"
#include "espnow_protocol.hpp"
#include "libxr.hpp"
#include "libxr_system.hpp"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "semaphore.hpp"
#include "thread.hpp"

namespace
{

namespace espnow = power_meter::espnow;

constexpr uint8_t kEspNowPmk[16] = {'P', 'M', 'v', '1', '-', 'E', 'S', 'P',
                                    '-', 'N', 'O', 'W', '-', 'P', 'M', 'K'};
constexpr uint8_t kBroadcastMac[6] = {0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};

constexpr uint32_t kPersistMagic = 0x524D5431u;  // "RMT1"
constexpr uint32_t kPersistSchema = 1u;

struct RemotePersistData
{
  uint32_t magic = kPersistMagic;
  uint32_t schema = kPersistSchema;
  uint8_t paired = 0u;
  uint8_t channel = CONFIG_PM_REMOTE_WIFI_CHANNEL;
  uint16_t lease_timeout_ms = 0u;
  uint32_t session_id = 0u;
  uint32_t seq_checkpoint = 1u;
  uint8_t host_mac[6] = {};
  uint8_t lmk[espnow::kLmkSize] = {};
  uint16_t reserved = 0u;
  uint32_t crc32 = 0u;
};

struct RxPacket
{
  uint8_t src_mac[6] = {};
  espnow::Frame frame{};
};

// Survives deep sleep so Portable Button Remote keeps strictly monotonic seq numbers.
RTC_DATA_ATTR uint32_t g_rtc_seq = 0u;
RTC_DATA_ATTR uint32_t g_rtc_session_id = 0u;

class RxRing
{
 public:
  static constexpr size_t kCap = 8u;

  bool Push(const RxPacket& pkt) noexcept
  {
    const size_t h = head_.load(std::memory_order_relaxed);
    const size_t next = (h + 1u == (kCap + 1u)) ? 0u : (h + 1u);
    if (next == tail_.load(std::memory_order_acquire))
    {
      return false;
    }
    buf_[h] = pkt;
    head_.store(next, std::memory_order_release);
    return true;
  }

  bool Pop(RxPacket& out) noexcept
  {
    const size_t t = tail_.load(std::memory_order_relaxed);
    if (t == head_.load(std::memory_order_acquire))
    {
      return false;
    }
    out = buf_[t];
    tail_.store((t + 1u == (kCap + 1u)) ? 0u : (t + 1u), std::memory_order_release);
    return true;
  }

 private:
  std::array<RxPacket, kCap + 1u> buf_{};
  std::atomic<size_t> head_{0u};
  std::atomic<size_t> tail_{0u};
};

RxRing g_rx_ring{};
LibXR::Semaphore* g_rx_sem = nullptr;
std::atomic<uint32_t> g_tx_done_seq{0u};
std::atomic<bool> g_tx_last_ok{false};

uint32_t NowMs() noexcept
{
  return static_cast<uint32_t>(LibXR::Timebase::GetMilliseconds());
}

uint32_t ComputePersistCrc(const RemotePersistData& data) noexcept
{
  const size_t len = offsetof(RemotePersistData, crc32);
  return espnow::ComputeCrc32(reinterpret_cast<const uint8_t*>(&data), len);
}

bool IsPersistValid(const RemotePersistData& data) noexcept
{
  if (data.magic != kPersistMagic || data.schema != kPersistSchema)
  {
    return false;
  }
  if (data.channel < 1u || data.channel > 13u)
  {
    return false;
  }
  return data.crc32 == ComputePersistCrc(data);
}

void SavePersist(LibXR::Database::Key<RemotePersistData>& key, RemotePersistData data)
{
  data.magic = kPersistMagic;
  data.schema = kPersistSchema;
  data.crc32 = ComputePersistCrc(data);
  (void)key.Set(data);
}

void SetLed(LibXR::ESP32GPIO& led, bool on)
{
#if defined(CONFIG_PM_REMOTE_LED_ACTIVE_LOW) && CONFIG_PM_REMOTE_LED_ACTIVE_LOW
  led.Write(!on);
#else
  led.Write(on);
#endif
}

void BlinkLed(LibXR::ESP32GPIO& led, uint8_t count, uint32_t on_ms, uint32_t off_ms)
{
  for (uint8_t i = 0u; i < count; ++i)
  {
    SetLed(led, true);
    LibXR::Thread::Sleep(on_ms);
    SetLed(led, false);
    if (i + 1u < count)
    {
      LibXR::Thread::Sleep(off_ms);
    }
  }
}

bool IsButtonPressed(LibXR::ESP32GPIO& gpio) { return !gpio.Read(); }

#if defined(CONFIG_PM_REMOTE_MODE_ESTOP) && CONFIG_PM_REMOTE_MODE_ESTOP
bool IsEstopAsserted(LibXR::ESP32GPIO& btn_off)
{
#if defined(CONFIG_PM_REMOTE_ESTOP_ACTIVE_HIGH) && CONFIG_PM_REMOTE_ESTOP_ACTIVE_HIGH
  return btn_off.Read();
#else
  return !btn_off.Read();
#endif
}
#endif

// ESP-NOW RX callback: strictly validate + enqueue only.
void OnEspNowRecv(const esp_now_recv_info_t* info, const uint8_t* data, int data_len)
{
  if (info == nullptr || info->src_addr == nullptr || data == nullptr ||
      data_len != static_cast<int>(espnow::kWireFrameSize))
  {
    return;
  }
  espnow::Frame frame{};
  if (espnow::DecodeFrame(data, static_cast<size_t>(data_len), frame) !=
      espnow::DecodeError::OK)
  {
    return;
  }
  RxPacket pkt{};
  std::memcpy(pkt.src_mac, info->src_addr, 6u);
  pkt.frame = frame;
  (void)g_rx_ring.Push(pkt);
  if (g_rx_sem != nullptr)
  {
    g_rx_sem->Post();
  }
}

// ESP-NOW TX callback: strictly atomic status update only.
void OnEspNowSend(const esp_now_send_info_t* tx_info, esp_now_send_status_t status)
{
  (void)tx_info;
  g_tx_last_ok.store(status == ESP_NOW_SEND_SUCCESS, std::memory_order_relaxed);
  g_tx_done_seq.fetch_add(1u, std::memory_order_release);
}

bool InitEspNowRadio(uint8_t channel)
{
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)
  {
    (void)nvs_flash_erase();
    err = nvs_flash_init();
  }
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
  {
    return false;
  }

  err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
  {
    return false;
  }

  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
  {
    return false;
  }

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  err = esp_wifi_init(&cfg);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
  {
    return false;
  }

  (void)esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK)
  {
    return false;
  }
  if (esp_wifi_start() != ESP_OK)
  {
    return false;
  }

  const uint8_t ch = (channel >= 1u && channel <= 13u) ? channel : 1u;
  (void)esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK)
  {
    return false;
  }
  (void)esp_now_set_pmk(kEspNowPmk);
  (void)esp_now_register_recv_cb(OnEspNowRecv);
  (void)esp_now_register_send_cb(OnEspNowSend);
  return true;
}

bool AddOrUpdatePeer(const uint8_t mac[6], const uint8_t lmk[16], bool encrypt)
{
  esp_now_peer_info_t peer{};
  std::memcpy(peer.peer_addr, mac, 6u);
  peer.channel = 0u;  // Follow active Wi-Fi primary channel.
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = encrypt;
  if (encrypt && lmk != nullptr)
  {
    std::memcpy(peer.lmk, lmk, 16u);
  }
  if (esp_now_is_peer_exist(mac))
  {
    return esp_now_mod_peer(&peer) == ESP_OK;
  }
  return esp_now_add_peer(&peer) == ESP_OK;
}

bool SendFrame(const uint8_t mac[6], const espnow::Frame& frame)
{
  uint8_t wire[espnow::kWireFrameSize] = {};
  size_t wire_len = 0u;
  if (espnow::EncodeFrame(frame, wire, sizeof(wire), &wire_len) !=
      espnow::DecodeError::OK)
  {
    return false;
  }
  return esp_now_send(mac, wire, wire_len) == ESP_OK;
}

uint32_t NextMonotonicSeq(RemotePersistData& persist,
                          LibXR::Database::Key<RemotePersistData>& key)
{
  if (g_rtc_session_id != persist.session_id || g_rtc_seq == 0u)
  {
    // Cold boot or new session: jump ahead of NVS checkpoint to guarantee monotonicity.
    g_rtc_session_id = persist.session_id;
    g_rtc_seq = (persist.seq_checkpoint == 0u) ? 1u : (persist.seq_checkpoint + 64u);
    persist.seq_checkpoint = g_rtc_seq;
    SavePersist(key, persist);
  }
  const uint32_t seq = g_rtc_seq++;
  if ((seq & 0x1Fu) == 0u)
  {
    persist.seq_checkpoint = seq;
    SavePersist(key, persist);
  }
  return seq;
}

bool RunPairingFlow(espnow::RemoteRole role, uint16_t lease_ms,
                    RemotePersistData& persist,
                    LibXR::Database::Key<RemotePersistData>& key, LibXR::ESP32GPIO& led,
                    LibXR::ESP32Watchdog* wdg)
{
  (void)AddOrUpdatePeer(kBroadcastMac, nullptr, false);

  const uint32_t start_ms = NowMs();
  uint32_t pair_seq = 1u;
  uint8_t scan_ch = (persist.channel >= 1u && persist.channel <= 13u)
                        ? persist.channel
                        : static_cast<uint8_t>(CONFIG_PM_REMOTE_WIFI_CHANNEL);
  bool led_state = false;

  while ((NowMs() - start_ms) < CONFIG_PM_REMOTE_PAIR_TIMEOUT_MS)
  {
    if (wdg != nullptr)
    {
      wdg->Feed();
    }
    (void)esp_wifi_set_channel(scan_ch, WIFI_SECOND_CHAN_NONE);

    espnow::PairReqPayload req{};
    req.role = static_cast<uint8_t>(role);
    req.wifi_channel = scan_ch;
    req.lease_timeout_ms = lease_ms;
    esp_fill_random(req.lmk, sizeof(req.lmk));

    const espnow::Frame req_frame = espnow::BuildPairReq(pair_seq++, req);
    (void)SendFrame(kBroadcastMac, req_frame);

    led_state = !led_state;
    SetLed(led, led_state);

    const uint32_t wait_until = NowMs() + 180u;
    while (static_cast<int32_t>(wait_until - NowMs()) > 0)
    {
      if (g_rx_sem != nullptr)
      {
        (void)g_rx_sem->Wait(30u);
      }
      RxPacket pkt{};
      while (g_rx_ring.Pop(pkt))
      {
        if (static_cast<espnow::MsgType>(pkt.frame.header.msg_type) !=
            espnow::MsgType::PAIR_ACK)
        {
          continue;
        }
        espnow::PairAckPayload ack{};
        if (!espnow::ExtractPayload(pkt.frame, ack))
        {
          continue;
        }
        if (static_cast<espnow::PairStatus>(ack.status) != espnow::PairStatus::ACCEPTED ||
            ack.assigned_session_id == 0u)
        {
          continue;
        }

        // Persist host MAC, LMK, channel, and session_id, then switch to encrypted
        // unicast.
        persist.paired = 1u;
        persist.channel = (ack.wifi_channel >= 1u && ack.wifi_channel <= 13u)
                              ? ack.wifi_channel
                              : scan_ch;
        persist.lease_timeout_ms = ack.lease_timeout_ms;
        persist.session_id = ack.assigned_session_id;
        persist.seq_checkpoint = 1u;
        std::memcpy(persist.host_mac, pkt.src_mac, 6u);
        std::memcpy(persist.lmk, ack.lmk, sizeof(persist.lmk));
        g_rtc_session_id = persist.session_id;
        g_rtc_seq = 1u;
        SavePersist(key, persist);

        (void)esp_wifi_set_channel(persist.channel, WIFI_SECOND_CHAN_NONE);
        (void)esp_now_del_peer(kBroadcastMac);
        (void)AddOrUpdatePeer(persist.host_mac, persist.lmk, true);

        BlinkLed(led, 3u, 80u, 80u);
        return true;
      }
    }

    // Cycle Wi-Fi channels 1..13 so pairing succeeds even if host changed channel.
    scan_ch = (scan_ch >= 13u) ? 1u : static_cast<uint8_t>(scan_ch + 1u);
  }

  (void)esp_now_del_peer(kBroadcastMac);
  SetLed(led, false);
  return false;
}

#if defined(CONFIG_PM_REMOTE_MODE_PORTABLE) && CONFIG_PM_REMOTE_MODE_PORTABLE

bool IsRtcWakePin(int gpio_num) noexcept { return gpio_num >= 0 && gpio_num <= 5; }

void EnterDeepSleepWithWake(LibXR::ESP32GPIO& btn_off, LibXR::ESP32GPIO& btn_on,
                            LibXR::ESP32GPIO& btn_pair, LibXR::ESP32GPIO& led)
{
  SetLed(led, false);

  // Wait briefly for user to release wake buttons so we don't immediately re-wake.
  const uint32_t wait_start = NowMs();
  while ((IsButtonPressed(btn_off) || IsButtonPressed(btn_on) ||
          IsButtonPressed(btn_pair)) &&
         (NowMs() - wait_start) < 3000u)
  {
    LibXR::Thread::Sleep(20);
  }

  (void)esp_now_deinit();
  (void)esp_wifi_stop();

  uint64_t wake_mask = 0ULL;
  if (IsRtcWakePin(CONFIG_PM_REMOTE_PIN_BTN_OFF))
  {
    wake_mask |= (1ULL << CONFIG_PM_REMOTE_PIN_BTN_OFF);
  }
  if (IsRtcWakePin(CONFIG_PM_REMOTE_PIN_BTN_ON))
  {
    wake_mask |= (1ULL << CONFIG_PM_REMOTE_PIN_BTN_ON);
  }
  if (IsRtcWakePin(CONFIG_PM_REMOTE_PIN_BTN_PAIR))
  {
    wake_mask |= (1ULL << CONFIG_PM_REMOTE_PIN_BTN_PAIR);
  }
  if (wake_mask != 0ULL)
  {
    (void)esp_deep_sleep_enable_gpio_wakeup(wake_mask, ESP_GPIO_WAKEUP_GPIO_LOW);
  }
  esp_deep_sleep_start();
}

void RunPortableMode(LibXR::ESP32GPIO& btn_off, LibXR::ESP32GPIO& btn_on,
                     LibXR::ESP32GPIO& btn_pair, LibXR::ESP32GPIO& led,
                     RemotePersistData& persist,
                     LibXR::Database::Key<RemotePersistData>& key)
{
  // Debounce wake button state (OFF always has strict priority over ON).
  LibXR::Thread::Sleep(15);
  const bool want_off = IsButtonPressed(btn_off);
  const bool want_on = !want_off && IsButtonPressed(btn_on);
  const bool want_pair = !want_off && !want_on && IsButtonPressed(btn_pair);

  if (!InitEspNowRadio(persist.channel))
  {
    BlinkLed(led, 4u, 60u, 60u);
    EnterDeepSleepWithWake(btn_off, btn_on, btn_pair, led);
  }

  if (want_pair || persist.paired == 0u)
  {
    (void)RunPairingFlow(espnow::RemoteRole::PORTABLE_BUTTON, 0u, persist, key, led,
                         nullptr);
    EnterDeepSleepWithWake(btn_off, btn_on, btn_pair, led);
  }

  (void)AddOrUpdatePeer(persist.host_mac, persist.lmk, true);

  espnow::CmdOutputPayload cmd{};
  if (want_off)
  {
    cmd.enabled = 0u;
    cmd.action = static_cast<uint8_t>(espnow::OutputAction::OFF);
  }
  else if (want_on)
  {
    cmd.enabled = 1u;
    cmd.action = static_cast<uint8_t>(espnow::OutputAction::ON);
  }
  else
  {
    cmd.enabled = 0u;
    cmd.action = static_cast<uint8_t>(espnow::OutputAction::QUERY);
  }

  const uint32_t request_id = NextMonotonicSeq(persist, key);
  bool got_ack = false;
  espnow::StatusAckPayload ack{};
  for (uint8_t attempt = 0u; attempt < 3u && !got_ack; ++attempt)
  {
    const uint32_t seq = attempt == 0U ? request_id : NextMonotonicSeq(persist, key);
    const auto payload = espnow::OutputAttempt(cmd, request_id, attempt != 0U);
    const espnow::Frame frame = espnow::BuildCmdOutput(persist.session_id, seq, payload);
    (void)SendFrame(persist.host_mac, frame);

    const uint32_t deadline = NowMs() + 180u;
    while (static_cast<int32_t>(deadline - NowMs()) > 0)
    {
      if (g_rx_sem != nullptr)
      {
        (void)g_rx_sem->Wait(30u);
      }
      RxPacket pkt{};
      while (g_rx_ring.Pop(pkt))
      {
        if (std::memcmp(pkt.src_mac, persist.host_mac, 6u) != 0)
        {
          continue;
        }
        if (static_cast<espnow::MsgType>(pkt.frame.header.msg_type) !=
            espnow::MsgType::STATUS_ACK)
        {
          continue;
        }
        if (pkt.frame.header.session_id != persist.session_id)
        {
          continue;
        }
        if (espnow::ExtractPayload(pkt.frame, ack) &&
            espnow::MatchesReceipt(ack, seq, request_id))
        {
          got_ack = true;
          break;
        }
      }
      if (got_ack)
      {
        break;
      }
    }
  }

  // Authoritative host receipt feedback on status LED.
  if (!got_ack)
  {
    // Link timeout / no host receipt: 4 rapid blinks.
    BlinkLed(led, 4u, 50u, 50u);
  }
  else if (ack.fault_code != 0u || ack.cmd_result != 0u)
  {
    // Host rejected command or fault is latched: 3 medium blinks.
    BlinkLed(led, 3u, 120u, 80u);
  }
  else if (ack.output_enabled != 0u)
  {
    // Host confirmed output ON: solid 400 ms glow.
    BlinkLed(led, 1u, 400u, 0u);
  }
  else
  {
    // Host confirmed output OFF: 2 crisp short blinks.
    BlinkLed(led, 2u, 80u, 80u);
  }

  EnterDeepSleepWithWake(btn_off, btn_on, btn_pair, led);
}

#else  // CONFIG_PM_REMOTE_MODE_ESTOP

[[noreturn]] void RunAlwaysOnEstopMode(LibXR::ESP32GPIO& btn_off,
                                       LibXR::ESP32GPIO& btn_pair, LibXR::ESP32GPIO& led,
                                       LibXR::ESP32Watchdog& wdg,
                                       RemotePersistData& persist,
                                       LibXR::Database::Key<RemotePersistData>& key)
{
  (void)InitEspNowRadio(persist.channel);
  if (persist.paired != 0u)
  {
    (void)AddOrUpdatePeer(persist.host_mac, persist.lmk, true);
  }

  bool estop_prev = false;
  uint8_t estop_debounce_cnt = 0u;
  bool estop_debounced = IsEstopAsserted(btn_off);
  uint32_t pair_hold_ms = 0u;
  uint32_t last_hb_ms = 0u;
  uint32_t hb_counter = 0u;
  uint32_t last_ack_ms = 0u;
  bool link_alive = false;
  bool host_faulted = false;

  while (true)
  {
    wdg.Feed();
    const uint32_t now_ms = NowMs();

    // 1. Fast 5 ms E-Stop sampling with 10 ms debounce.
    const bool raw_estop = IsEstopAsserted(btn_off);
    if (raw_estop != estop_debounced)
    {
      if (++estop_debounce_cnt >= 2u)
      {
        estop_debounced = raw_estop;
        estop_debounce_cnt = 0u;
      }
    }
    else
    {
      estop_debounce_cnt = 0u;
    }

    // 2. Long-press PAIR button (1.5 s) or unpaired boot triggers pairing flow.
    if (IsButtonPressed(btn_pair))
    {
      pair_hold_ms += 5u;
      if (pair_hold_ms >= 1500u)
      {
        pair_hold_ms = 0u;
        (void)RunPairingFlow(espnow::RemoteRole::ALWAYS_ON_ESTOP,
                             CONFIG_PM_REMOTE_LEASE_MS, persist, key, led, &wdg);
        last_ack_ms = NowMs();
        link_alive = (persist.paired != 0u);
      }
    }
    else
    {
      pair_hold_ms = 0u;
    }

    if (persist.paired != 0u)
    {
      // 3. Immediate E-Stop burst on press edge. Release NEVER sends ON!
      if (estop_debounced && !estop_prev)
      {
        for (uint8_t burst = 0u; burst < 3u; ++burst)
        {
          const uint32_t seq = NextMonotonicSeq(persist, key);
          espnow::EstopPayload estop{};
          estop.reason = static_cast<uint8_t>(espnow::EstopReason::BUTTON_PRESS);
          estop.latched = 1u;
          estop.request_id = seq;
          const espnow::Frame f = espnow::BuildEstop(persist.session_id, seq, estop);
          (void)SendFrame(persist.host_mac, f);
          LibXR::Thread::Sleep(15);
          wdg.Feed();
        }
        last_hb_ms = NowMs();
      }
      estop_prev = estop_debounced;

      // 4. Periodic lease heartbeat (keeps host lease alive; never enables output).
      if ((now_ms - last_hb_ms) >= CONFIG_PM_REMOTE_HEARTBEAT_MS)
      {
        last_hb_ms = now_ms;
        const uint32_t seq = NextMonotonicSeq(persist, key);
        espnow::HeartbeatPayload hb{};
        hb.role = static_cast<uint8_t>(espnow::RemoteRole::ALWAYS_ON_ESTOP);
        hb.estop_asserted = estop_debounced ? 1u : 0u;
        hb.battery_mv = 0u;
        hb.uptime_ms = now_ms;
        hb.lease_ms = CONFIG_PM_REMOTE_LEASE_MS;

        // Request STATUS_ACK every 2nd heartbeat to supervise bidirectional link health.
        const uint8_t flags =
            espnow::kFlagEncrypted |
            (((hb_counter++ & 1u) == 0u) ? espnow::kFlagAckRequested : 0u);
        const espnow::Frame f =
            espnow::BuildHeartbeat(persist.session_id, seq, hb, flags);
        (void)SendFrame(persist.host_mac, f);
      }

      // 5. Drain host STATUS_ACK receipts.
      RxPacket pkt{};
      while (g_rx_ring.Pop(pkt))
      {
        if (std::memcmp(pkt.src_mac, persist.host_mac, 6u) != 0)
        {
          continue;
        }
        if (static_cast<espnow::MsgType>(pkt.frame.header.msg_type) !=
            espnow::MsgType::STATUS_ACK)
        {
          continue;
        }
        if (pkt.frame.header.session_id != persist.session_id)
        {
          continue;
        }
        espnow::StatusAckPayload ack{};
        if (espnow::ExtractPayload(pkt.frame, ack))
        {
          last_ack_ms = now_ms;
          link_alive = true;
          host_faulted = (ack.fault_code != 0u);
        }
      }

      // 6. Link-loss supervision.
      if (link_alive && (now_ms - last_ack_ms) > CONFIG_PM_REMOTE_LEASE_MS)
      {
        link_alive = false;
      }

      // 7. LED status indication:
      //    - E-Stop pressed or host faulted: solid ON
      //    - Link lost: rapid 120 ms blink
      //    - Linked & healthy: brief 60 ms pulse every 1000 ms
      if (estop_debounced || host_faulted)
      {
        SetLed(led, true);
      }
      else if (!link_alive)
      {
        SetLed(led, ((now_ms / 120u) & 1u) != 0u);
      }
      else
      {
        SetLed(led, (now_ms % 1000u) < 60u);
      }
    }
    else
    {
      // Unpaired idle indicator: slow double-pulse waiting for PAIR button.
      const uint32_t phase = now_ms % 1500u;
      SetLed(led, (phase < 100u) || (phase >= 200u && phase < 300u));
    }

    LibXR::Thread::Sleep(5);
  }
}

#endif  // CONFIG_PM_REMOTE_MODE_PORTABLE

}  // namespace

[[noreturn]] void RemoteAppMain()
{
  static LibXR::ESP32Timebase timebase;
  LibXR::PlatformInit();

  static LibXR::Semaphore rx_sem(0);
  g_rx_sem = &rx_sem;

  static LibXR::ESP32GPIO btn_off(static_cast<gpio_num_t>(CONFIG_PM_REMOTE_PIN_BTN_OFF));
  static LibXR::ESP32GPIO btn_on(static_cast<gpio_num_t>(CONFIG_PM_REMOTE_PIN_BTN_ON));
  static LibXR::ESP32GPIO btn_pair(
      static_cast<gpio_num_t>(CONFIG_PM_REMOTE_PIN_BTN_PAIR));
  static LibXR::ESP32GPIO led(static_cast<gpio_num_t>(CONFIG_PM_REMOTE_PIN_LED));

  btn_off.SetConfig({LibXR::GPIO::Direction::INPUT, LibXR::GPIO::Pull::UP});
  btn_on.SetConfig({LibXR::GPIO::Direction::INPUT, LibXR::GPIO::Pull::UP});
  btn_pair.SetConfig({LibXR::GPIO::Direction::INPUT, LibXR::GPIO::Pull::UP});
  led.SetConfig({LibXR::GPIO::Direction::OUTPUT_PUSH_PULL, LibXR::GPIO::Pull::NONE});
  SetLed(led, false);

  static LibXR::ESP32NvsFlashDatabase db("remote_cfg");
  RemotePersistData def{};
  def.crc32 = ComputePersistCrc(def);
  static LibXR::Database::Key<RemotePersistData> persist_key(db, "pair_v1", def);

  RemotePersistData persist = persist_key.data_;
  if (!IsPersistValid(persist))
  {
    persist = def;
    SavePersist(persist_key, persist);
  }

#if defined(CONFIG_PM_REMOTE_MODE_PORTABLE) && CONFIG_PM_REMOTE_MODE_PORTABLE
  RunPortableMode(btn_off, btn_on, btn_pair, led, persist, persist_key);
  while (true)
  {
    LibXR::Thread::Sleep(1000);
  }
#else
  static LibXR::ESP32Watchdog wdg(2000, 500);
  RunAlwaysOnEstopMode(btn_off, btn_pair, led, wdg, persist, persist_key);
#endif
}
