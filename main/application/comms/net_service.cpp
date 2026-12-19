#include "comms/net_service.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "comms/usb_console.hpp"
#include "comms/web_assets.hpp"

#if defined(ESP_PLATFORM)
#include "esp_mac.h"
#include "esp_random.h"
#include "nvs_flash.h"
#endif

namespace power_meter::comms
{

namespace
{

#if defined(ESP_PLATFORM)
// Shared 16-byte ESP-NOW v1 Primary Master Key (must match remote/ firmware).
constexpr uint8_t kEspNowPmk[16] = {'P', 'M', 'v', '1', '-', 'E', 'S', 'P',
                                    '-', 'N', 'O', 'W', '-', 'P', 'M', 'K'};

size_t SafeSnprintfLen(int n, size_t cap) noexcept
{
  if (n <= 0 || cap == 0U)
  {
    return 0U;
  }
  const size_t un = static_cast<size_t>(n);
  return (un >= cap) ? (cap - 1U) : un;
}

void SetCorsHeaders(httpd_req_t* req) noexcept
{
  (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Private-Network", "true");
}

uint32_t PackMacLo(const uint8_t mac[6]) noexcept
{
  return static_cast<uint32_t>(mac[0]) | (static_cast<uint32_t>(mac[1]) << 8U) |
         (static_cast<uint32_t>(mac[2]) << 16U) | (static_cast<uint32_t>(mac[3]) << 24U);
}

uint16_t PackMacHi(const uint8_t mac[6]) noexcept
{
  return static_cast<uint16_t>(mac[4]) |
         static_cast<uint16_t>(static_cast<uint16_t>(mac[5]) << 8U);
}

bool IsZeroBytes(const uint8_t* data, size_t len) noexcept
{
  for (size_t i = 0U; i < len; ++i)
  {
    if (data[i] != 0U)
    {
      return false;
    }
  }
  return true;
}

RemoteMode ToRemoteMode(espnow::RemoteRole role) noexcept
{
  switch (role)
  {
    case espnow::RemoteRole::PORTABLE_BUTTON:
      return RemoteMode::PORTABLE_BUTTON;
    case espnow::RemoteRole::ALWAYS_ON_ESTOP:
      return RemoteMode::ALWAYS_ON_ESTOP;
    default:
      return RemoteMode::NONE;
  }
}
#endif

}  // namespace

#if defined(ESP_PLATFORM)
NetService* NetService::active_instance_ = nullptr;
#endif

size_t FormatHttpStatusJson(const PowerSnapshot& snap, const NetStatus& net,
                            DisplayRotation rotation, char* out_buf,
                            size_t out_cap) noexcept
{
  using json::Bool;
  using json::StatusNumber;
  json::Writer out(out_buf, out_cap);
  out.Append(
      "{\"version\":%u,\"board\":\"%s\",\"rotation\":%u,"
      "\"power\":{\"state\":\"%s\",\"output_enabled\":%s,\"enable_epoch\":%u,"
      "\"last_source\":\"%s\",\"fault\":\"%s\",\"fault_code\":%u,"
      "\"fault_peak\":%s,\"fault_threshold\":%s,\"condition_cleared\":%s,"
      "\"local_confirmed\":%s,\"buzzer_muted\":%s,\"remote_lease_active\":%s,"
      "\"remote_lease_remaining_ms\":%u,\"on_duration_ms\":%u,\"sensor_online\":%s},",
      static_cast<unsigned>(APP_PROTOCOL_VERSION), ToString(snap.board_variant),
      static_cast<unsigned>(json::RotationDegrees(rotation)), ToString(snap.state),
      Bool(snap.output_enabled), static_cast<unsigned>(snap.enable_epoch),
      ToString(snap.last_control_source), ToString(snap.fault.code),
      static_cast<unsigned>(snap.fault.code),
      StatusNumber(snap.fault.trigger_value, 3).text,
      StatusNumber(snap.fault.threshold_value, 3).text,
      Bool(snap.fault.condition_cleared), Bool(snap.fault.local_confirmed),
      Bool(snap.buzzer_muted), Bool(snap.remote_lease_active),
      static_cast<unsigned>(snap.remote_lease_remaining_ms),
      static_cast<unsigned>(snap.on_duration_ms), Bool(snap.sensor_online));
  const auto& m = snap.sample;
  const auto& e = snap.energy;
  out.Append(
      "\"meter\":{\"valid\":%s,\"seq\":%u,\"bus_voltage_v\":%s,\"current_a\":%s,"
      "\"power_w\":%s,\"die_temp_c\":%s,\"has_die_temp\":%s,\"sample_age_ms\":%u,"
      "\"effective_hz\":%s,\"charge_mah\":%s,\"energy_mwh\":%s,"
      "\"peak_v\":%s,\"peak_i\":%s,\"peak_p\":%s,",
      Bool(m.valid), static_cast<unsigned>(m.seq), StatusNumber(m.bus_voltage_v, 4).text,
      StatusNumber(m.current_a, 4).text, StatusNumber(m.power_w, 3).text,
      StatusNumber(m.die_temp_c, 2).text, Bool(m.has_die_temp),
      static_cast<unsigned>(snap.sample_age_ms),
      StatusNumber(e.effective_sample_hz, 1).text, StatusNumber(e.mah, 3).text,
      StatusNumber(e.mwh, 3).text, StatusNumber(e.peak_voltage_v, 4).text,
      StatusNumber(e.peak_current_a, 4).text, StatusNumber(e.peak_power_w, 3).text);
  out.Append(
      "\"sensor\":\"%s\",\"shunt_voltage_v\":%s,\"active_runtime_ms\":%u,\"poll_hz\":%s,"
      "\"valid_samples\":%u},"
      "\"net\":{\"wifi_enabled\":%s,\"mode\":\"%s\",\"ip\":\"%.15s\",",
      ToString(m.source), StatusNumber(m.shunt_voltage_v, 6).text,
      static_cast<unsigned>(e.active_runtime_ms), StatusNumber(e.poll_hz, 1).text,
      static_cast<unsigned>(e.valid_samples), Bool(net.wifi_enabled), ToString(net.mode),
      net.ip);
  out.AppendNetwork(net);
  out.Append("}");
  out.AppendMonitor(snap.monitor);
  out.Append("}");
  return out.Size();
}

size_t FormatHttpSettingsJson(const SettingsData& s, char* out_buf,
                              size_t out_cap) noexcept
{
  json::Writer out(out_buf, out_cap);
  out.Append("{\"version\":%u,\"settings\":{",
             static_cast<unsigned>(APP_PROTOCOL_VERSION));
  out.AppendSettings(s);
  out.Append(
      "},\"calibration\":{\"shunt_gain\":%.9g,\"voltage_gain\":%.9g,"
      "\"current_offset_a\":%.9g,\"voltage_offset_v\":%.9g}}",
      static_cast<double>(s.calibration.shunt_gain),
      static_cast<double>(s.calibration.voltage_gain),
      static_cast<double>(s.calibration.current_offset_a),
      static_cast<double>(s.calibration.voltage_offset_v));
  return out.Size();
}

size_t FormatDiagnosticsJson(uint32_t uptime_ms, const DisplayStats& d,
                             DisplayRotation rotation, uint32_t request_id,
                             bool include_usb_envelope, char* out_buf,
                             size_t out_cap) noexcept
{
  json::Writer out(out_buf, out_cap);
  if (include_usb_envelope)
    out.Append("{\"v\":%u,\"request_id\":%u,\"ok\":true,",
               static_cast<unsigned>(APP_PROTOCOL_VERSION),
               static_cast<unsigned>(request_id));
  else
    out.Append("{\"version\":%u,", static_cast<unsigned>(APP_PROTOCOL_VERSION));
  out.Append(
      "\"uptime_ms\":%u,\"ready\":%s,\"mode\":%u,\"page\":%u,\"fps\":%s,\"frame_ms\":%u,"
      "\"frames\":%u,\"errors\":%u,\"last_error\":%d,\"failed_y\":%d,\"reset_reason\":%u,"
      "\"left_clicks\":%u,\"right_clicks\":%u,\"ui_stack_free\":%u,\"input_stack_free\":%"
      "u,"
      "\"low_mask\":%u,\"low_samples\":[%u,%u,%u,%u],\"rotation\":%u,"
      "\"gpio10_command\":%s,\"gpio10_level\":%s}%s",
      static_cast<unsigned>(uptime_ms), json::Bool(d.ready),
      static_cast<unsigned>(d.mode), static_cast<unsigned>(d.page),
      json::StatusNumber(d.fps, 1).text, static_cast<unsigned>(d.frame_ms),
      static_cast<unsigned>(d.frames), static_cast<unsigned>(d.errors), d.last_error,
      d.failed_y, static_cast<unsigned>(d.reset_reason),
      static_cast<unsigned>(d.left_clicks), static_cast<unsigned>(d.right_clicks),
      static_cast<unsigned>(d.ui_stack_free), static_cast<unsigned>(d.input_stack_free),
      static_cast<unsigned>(d.low_mask), static_cast<unsigned>(d.low_samples[0]),
      static_cast<unsigned>(d.low_samples[1]), static_cast<unsigned>(d.low_samples[2]),
      static_cast<unsigned>(d.low_samples[3]),
      static_cast<unsigned>(json::RotationDegrees(rotation)),
      json::Bool(d.gpio10_command),
      d.gpio10_level < 0 ? "null" : json::Bool(d.gpio10_level != 0),
      include_usb_envelope ? "\n" : "");
  return out.Size();
}

CommandResult ExecuteDisplayAction(const char* action, IAppFacade& facade,
                                   CommandSource source) noexcept
{
  if (!action) return CommandResult::REJECTED_INVALID_ARG;
  if (std::strcmp(action, "rotate") == 0)
  {
    // UIManager observes settings changes and applies the new rotation once.
    auto s = facade.GetSettings();
    s.rotation = s.rotation == DisplayRotation::DEG_90 ? DisplayRotation::DEG_270
                                                       : DisplayRotation::DEG_90;
    return facade.UpdateSettings(s, source);
  }
  if (std::strcmp(action, "beep") == 0)
  {
    facade.PostAlarmEvent({AlarmEventType::KEY_CLICK, facade.NowMs()});
    return CommandResult::OK;
  }
  struct Action
  {
    const char* name;
    UiEventType type;
  };
  static constexpr Action actions[] = {{"prev", UiEventType::PAGE_PREV},
                                       {"next", UiEventType::PAGE_NEXT},
                                       {"diag_on", UiEventType::ENTER_DIAGNOSTIC},
                                       {"diag_off", UiEventType::EXIT_DIAGNOSTIC},
                                       {"diag_toggle", UiEventType::TOGGLE_DIAGNOSTIC},
                                       {"reinit", UiEventType::REINIT_DISPLAY}};
  for (const auto& entry : actions)
  {
    if (std::strcmp(action, entry.name) == 0)
    {
      facade.PostUiEvent({entry.type, source, facade.NowMs()});
      return CommandResult::OK;
    }
  }
  return CommandResult::REJECTED_INVALID_ARG;
}

CommandResult ForgetPairedRemote(IAppFacade& facade, CommandSource source) noexcept
{
  const auto closed = facade.RequestEspNowPairing(false, source);
  if (closed != CommandResult::OK) return closed;
  auto s = facade.GetSettings();
  s.espnow_paired = false;
  std::memset(s.espnow_peer_mac, 0, sizeof(s.espnow_peer_mac));
  std::memset(s.espnow_lmk, 0, sizeof(s.espnow_lmk));
  s.remote_estop_lease_required = false;
  return facade.UpdateSettings(s, source);
}

NetService::NetService(IAppFacade& facade) noexcept : facade_(facade) {}

CommandResult NetService::RequestWifiEnable(bool enable, WifiMode mode,
                                            uint32_t delay_ms) noexcept
{
  if (enable && mode == WifiMode::OFF)
  {
    return CommandResult::REJECTED_INVALID_ARG;
  }
  NetCtrlMsg msg{};
  msg.kind = NetCtrlKind::WIFI_SET;
  msg.enable = enable;
  msg.wifi_mode = enable ? mode : WifiMode::OFF;
  msg.param_ms = delay_ms;
  if (!ctrl_queue_.Put(msg))
  {
    return CommandResult::REJECTED_QUEUE_FULL;
  }
#if defined(ESP_PLATFORM)
  WakeTask();
#endif
  return CommandResult::OK;
}

CommandResult NetService::RequestEspNowPairing(bool enable, uint32_t window_ms) noexcept
{
  NetCtrlMsg msg{};
  msg.kind = NetCtrlKind::PAIR_SET;
  msg.enable = enable;
  msg.param_ms = (window_ms == 0U) ? kDefaultPairingWindowMs : window_ms;
  if (!ctrl_queue_.Put(msg))
  {
    return CommandResult::REJECTED_QUEUE_FULL;
  }
#if defined(ESP_PLATFORM)
  WakeTask();
#endif
  return CommandResult::OK;
}

void NetService::NotifySettingsChanged() noexcept
{
  settings_changed_.store(true, std::memory_order_release);
#if defined(ESP_PLATFORM)
  WakeTask();
#endif
}

#if defined(ESP_PLATFORM)

void NetService::Start(uint32_t stack_bytes, LibXR::Thread::Priority priority)
{
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
  {
    return;
  }
  active_instance_ = this;
  running_.store(true, std::memory_order_release);
  thread_.Create(this, TaskEntry, "net_service", stack_bytes, priority);
}

void NetService::TaskEntry(NetService* self)
{
  if (self != nullptr)
  {
    self->RunLoop();
  }
}

void NetService::WakeTask() noexcept { wake_sem_.Post(); }

void NetService::RunLoop()
{
  status_ = NetStatus{};
  uint8_t sta_mac[6] = {};
  if (esp_read_mac(sta_mac, ESP_MAC_WIFI_STA) == ESP_OK)
  {
    json::FormatMacString(sta_mac, status_.mac);
  }
  SyncPairedPeerFromSettings();
  const auto boot_mode = facade_.GetSettings().ActiveWifiMode();
  if (boot_mode != WifiMode::OFF)
  {
    (void)ConfigureWifiAndHttp(true, boot_mode);
  }
  PublishStatusSnapshot();

  while (running_.load(std::memory_order_acquire))
  {
    if (settings_changed_.exchange(false, std::memory_order_acq_rel))
    {
      HandleCtrlMsg(NetCtrlMsg{});
    }
    NetCtrlMsg ctrl{};
    while (ctrl_queue_.Get(ctrl))
    {
      HandleCtrlMsg(ctrl);
    }

    WifiEventMsg wevt{};
    while (wifi_event_queue_.Get(wevt))
    {
      HandleWifiEventMsg(wevt);
    }

    EspNowRxItem rx{};
    while (espnow_rx_queue_.Get(rx))
    {
      HandleEspNowRxItem(rx);
    }

    const uint32_t now_ms = facade_.NowMs();
    if (pending_wifi_reconfig_ && static_cast<int32_t>(now_ms - pending_wifi_at_ms_) >= 0)
    {
      pending_wifi_reconfig_ = false;
      (void)ConfigureWifiAndHttp(pending_wifi_enable_, pending_wifi_mode_);
      PublishStatusSnapshot();
    }
    if (status_.remote.pairing_active &&
        static_cast<int32_t>(now_ms - pairing_deadline_ms_) >= 0)
    {
      status_.remote.pairing_active = false;
      PublishStatusSnapshot();
    }

    if (status_.remote.paired && status_.remote.link_alive)
    {
      const SettingsData s = facade_.GetSettings();
      const uint32_t link_timeout =
          (s.protection.remote_lease_timeout_ms > kDefaultRemoteLinkTimeoutMs)
              ? s.protection.remote_lease_timeout_ms
              : kDefaultRemoteLinkTimeoutMs;
      if ((now_ms - status_.remote.last_rx_ms) > link_timeout)
      {
        status_.remote.link_alive = false;
        PublishStatusSnapshot();
      }
    }

    if ((now_ms - last_status_pub_ms_) >= 250U)
    {
      const PowerSnapshot psnap = facade_.GetPowerSnapshot();
      status_.remote.lease_active = psnap.remote_lease_active;
      status_.remote.lease_remaining_ms = psnap.remote_lease_remaining_ms;
      PublishStatusSnapshot();
    }

    (void)wake_sem_.Wait(50U);
  }
}

void NetService::HandleCtrlMsg(const NetCtrlMsg& msg)
{
  switch (msg.kind)
  {
    case NetCtrlKind::WIFI_SET:
      // An immediate request also supersedes a previously scheduled change.
      pending_wifi_reconfig_ = msg.param_ms > 0U;
      if (pending_wifi_reconfig_)
      {
        pending_wifi_enable_ = msg.enable;
        pending_wifi_mode_ = msg.wifi_mode;
        pending_wifi_at_ms_ = facade_.NowMs() + msg.param_ms;
        break;
      }
      (void)ConfigureWifiAndHttp(msg.enable, msg.wifi_mode);
      PublishStatusSnapshot();
      break;

    case NetCtrlKind::PAIR_SET:
      if (msg.enable)
      {
        if (!wifi_started_)
        {
          // Bring up lightweight STA radio for ESP-NOW pairing without exposing HTTP.
          if (EnsureRadioStackInitialized())
          {
            (void)esp_wifi_set_mode(WIFI_MODE_STA);
            if (esp_wifi_start() == ESP_OK)
            {
              wifi_started_ = true;
              const SettingsData s = facade_.GetSettings();
              (void)esp_wifi_set_channel(s.espnow_channel, WIFI_SECOND_CHAN_NONE);
              status_.channel = s.espnow_channel;
            }
          }
        }
        if (wifi_started_ && StartEspNow())
        {
          status_.remote.pairing_active = true;
          pairing_deadline_ms_ = facade_.NowMs() + msg.param_ms;
        }
      }
      else
      {
        status_.remote.pairing_active = false;
      }
      PublishStatusSnapshot();
      break;

    case NetCtrlKind::RELOAD_SETTINGS:
      SyncPairedPeerFromSettings();
      if (wifi_started_ && !status_.connected && status_.mode != WifiMode::STA)
      {
        const SettingsData s = facade_.GetSettings();
        (void)esp_wifi_set_channel(s.espnow_channel, WIFI_SECOND_CHAN_NONE);
        status_.channel = s.espnow_channel;
      }
      PublishStatusSnapshot();
      break;
  }
}

void NetService::HandleWifiEventMsg(const WifiEventMsg& msg)
{
  if (msg.is_ip_event)
  {
    if (status_.mode != WifiMode::STA) return;
    if (msg.event_id == IP_EVENT_STA_GOT_IP)
    {
      status_.connected = true;
      esp_ip4_addr_t addr{};
      addr.addr = msg.ip_addr;
      std::snprintf(status_.ip, sizeof(status_.ip), IPSTR, IP2STR(&addr));
      wifi_ap_record_t ap_info{};
      if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK)
      {
        status_.rssi = ap_info.rssi;
        status_.channel = ap_info.primary;
      }
      PublishStatusSnapshot();
    }
    else if (msg.event_id == IP_EVENT_STA_LOST_IP)
    {
      status_.connected = false;
      std::snprintf(status_.ip, sizeof(status_.ip), "0.0.0.0");
      PublishStatusSnapshot();
    }
    return;
  }

  switch (msg.event_id)
  {
    case WIFI_EVENT_AP_START:
      if (status_.mode != WifiMode::AP) break;
      status_.ap_running = true;
      if (netif_ap_ != nullptr)
      {
        esp_netif_ip_info_t ip_info{};
        if (esp_netif_get_ip_info(netif_ap_, &ip_info) == ESP_OK)
        {
          std::snprintf(status_.ip, sizeof(status_.ip), IPSTR, IP2STR(&ip_info.ip));
        }
      }
      PublishStatusSnapshot();
      break;

    case WIFI_EVENT_AP_STOP:
      status_.ap_running = false;
      status_.sta_clients = 0U;
      PublishStatusSnapshot();
      break;

    case WIFI_EVENT_AP_STACONNECTED:
      if (status_.sta_clients < 255U)
      {
        ++status_.sta_clients;
      }
      PublishStatusSnapshot();
      break;

    case WIFI_EVENT_AP_STADISCONNECTED:
      if (status_.sta_clients > 0U)
      {
        --status_.sta_clients;
      }
      PublishStatusSnapshot();
      break;

    case WIFI_EVENT_STA_START:
      if (status_.wifi_enabled && status_.mode == WifiMode::STA)
      {
        (void)esp_wifi_connect();
      }
      break;

    case WIFI_EVENT_STA_DISCONNECTED:
      if (status_.mode != WifiMode::STA) break;
      status_.connected = false;
      status_.rssi = 0;
      std::snprintf(status_.ip, sizeof(status_.ip), "0.0.0.0");
      if (status_.wifi_enabled && status_.mode == WifiMode::STA)
      {
        (void)esp_wifi_connect();
      }
      PublishStatusSnapshot();
      break;

    default:
      break;
  }
}

bool NetService::EnsureRadioStackInitialized()
{
  if (stack_inited_)
  {
    return true;
  }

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

  if (netif_sta_ == nullptr)
  {
    netif_sta_ = esp_netif_create_default_wifi_sta();
  }
  if (netif_ap_ == nullptr)
  {
    netif_ap_ = esp_netif_create_default_wifi_ap();
  }

  wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
  err = esp_wifi_init(&init_cfg);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
  {
    return false;
  }

  (void)esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, OnWifiEvent,
                                            this, &wifi_evt_handle_);
  (void)esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, OnWifiEvent, this,
                                            &ip_evt_handle_);
  (void)esp_wifi_set_storage(WIFI_STORAGE_RAM);

  stack_inited_ = true;
  return true;
}

bool NetService::ConfigureWifiAndHttp(bool enable, WifiMode mode)
{
  // Discard the old interface address before the next AP start or STA DHCP event.
  status_.connected = false;
  status_.ap_running = false;
  status_.sta_clients = 0U;
  status_.rssi = 0;
  std::snprintf(status_.ip, sizeof(status_.ip), "0.0.0.0");
  if (!enable || mode == WifiMode::OFF)
  {
    StopHttpServer();
    StopEspNow();
    if (wifi_started_)
    {
      (void)esp_wifi_stop();
      wifi_started_ = false;
    }
    status_.wifi_enabled = false;
    status_.mode = WifiMode::OFF;
    status_.http_running = false;
    status_.espnow_ready = false;
    status_.remote.pairing_active = false;
    status_.ssid[0] = '\0';
    return true;
  }

  if (!EnsureRadioStackInitialized())
  {
    return false;
  }

  StopHttpServer();
  StopEspNow();
  if (wifi_started_)
  {
    (void)esp_wifi_stop();
    wifi_started_ = false;
  }

  const SettingsData s = facade_.GetSettings();
  status_.wifi_enabled = true;
  status_.mode = mode;
  status_.channel = s.espnow_channel;

  if (mode == WifiMode::AP)
  {
    // Use APSTA so SoftAP serves HTTP while WIFI_IF_STA handles encrypted ESP-NOW
    // uniformly.
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK)
    {
      return false;
    }

    wifi_config_t ap_cfg{};
    const size_t ssid_len = std::strlen(s.wifi_ap_ssid);
    const size_t copy_ssid = (ssid_len > 32U) ? 32U : ssid_len;
    std::memcpy(ap_cfg.ap.ssid, s.wifi_ap_ssid, copy_ssid);
    ap_cfg.ap.ssid_len = static_cast<uint8_t>(copy_ssid);
    ap_cfg.ap.channel = s.espnow_channel;
    ap_cfg.ap.max_connection = 4U;

    const size_t pass_len = std::strlen(s.wifi_ap_pass);
    if (pass_len >= 8U)
    {
      const size_t copy_pass = (pass_len > 64U) ? 64U : pass_len;
      std::memcpy(ap_cfg.ap.password, s.wifi_ap_pass, copy_pass);
      ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    }
    else
    {
      ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    if (esp_wifi_set_config(WIFI_IF_AP, &ap_cfg) != ESP_OK)
    {
      return false;
    }
    std::snprintf(status_.ssid, sizeof(status_.ssid), "%s", s.wifi_ap_ssid);
  }
  else
  {
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK)
    {
      return false;
    }

    wifi_config_t sta_cfg{};
    const size_t ssid_len = std::strlen(s.wifi_sta_ssid);
    const size_t copy_ssid = (ssid_len > 32U) ? 32U : ssid_len;
    std::memcpy(sta_cfg.sta.ssid, s.wifi_sta_ssid, copy_ssid);
    const size_t pass_len = std::strlen(s.wifi_sta_pass);
    const size_t copy_pass = (pass_len > 64U) ? 64U : pass_len;
    std::memcpy(sta_cfg.sta.password, s.wifi_sta_pass, copy_pass);

    if (esp_wifi_set_config(WIFI_IF_STA, &sta_cfg) != ESP_OK)
    {
      return false;
    }
    std::snprintf(status_.ssid, sizeof(status_.ssid), "%s", s.wifi_sta_ssid);
  }

  if (esp_wifi_start() != ESP_OK)
  {
    return false;
  }
  wifi_started_ = true;
  // Avoid waiting for the phone hotspot's DTIM between dashboard requests.
  if (mode == WifiMode::STA) (void)esp_wifi_set_ps(WIFI_PS_NONE);

  if (mode == WifiMode::AP)
  {
    (void)esp_wifi_set_channel(s.espnow_channel, WIFI_SECOND_CHAN_NONE);
  }

  (void)StartEspNow();
  (void)StartHttpServer();
  return true;
}

bool NetService::StartHttpServer()
{
  if (httpd_ != nullptr)
  {
    status_.http_running = true;
    return true;
  }

  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 8192U;
  cfg.task_priority = tskIDLE_PRIORITY + 2U;
  cfg.max_uri_handlers = 18U;
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  cfg.lru_purge_enable = true;

  if (httpd_start(&httpd_, &cfg) != ESP_OK)
  {
    httpd_ = nullptr;
    status_.http_running = false;
    return false;
  }

  const httpd_uri_t uris[] = {
      {"/", HTTP_GET, HandleHttpIndex, this},
      {"/api/v1/status", HTTP_GET, HandleHttpGetStatus, this},
      {"/api/v1/diagnostics", HTTP_GET, HandleHttpGetDiagnostics, this},
      {"/api/v1/display", HTTP_POST, HandleHttpPostDisplay, this},
      {"/api/v1/wifi", HTTP_POST, HandleHttpPostWifi, this},
      {"/api/v1/remote/pair", HTTP_POST, HandleHttpPostRemotePair, this},
      {"/api/v1/waveform", HTTP_GET, HandleHttpGetWaveform, this},
      {"/api/v1/output", HTTP_PUT, HandleHttpPutOutput, this},
      {"/api/v1/fault/clear", HTTP_POST, HandleHttpPostFaultClear, this},
      {"/api/v1/energy/reset", HTTP_POST, HandleHttpPostEnergyReset, this},
      {"/api/v1/settings", HTTP_GET, HandleHttpGetSettings, this},
      {"/api/v1/settings", HTTP_PUT, HandleHttpPutSettings, this},
      {"/api/v1/monitor/history", HTTP_POST, HandleHttpMonitorHistory, this},
      {"/api/v1/monitor", HTTP_POST, HandleHttpPostMonitor, this},
      {"/api/v1/calibrate", HTTP_POST, HandleHttpPostCalibrate, this},
      {"/*", HTTP_OPTIONS, HandleHttpOptions, this},
  };
  for (const auto& u : uris)
  {
    (void)httpd_register_uri_handler(httpd_, &u);
  }

  status_.http_running = true;
  return true;
}

void NetService::StopHttpServer()
{
  if (httpd_ != nullptr)
  {
    (void)httpd_stop(httpd_);
    httpd_ = nullptr;
  }
  status_.http_running = false;
}

bool NetService::StartEspNow()
{
  if (espnow_started_)
  {
    status_.espnow_ready = true;
    return true;
  }

  if (esp_now_init() != ESP_OK)
  {
    status_.espnow_ready = false;
    return false;
  }
  (void)esp_now_set_pmk(kEspNowPmk);
  (void)esp_now_register_recv_cb(OnEspNowRecv);
  (void)esp_now_register_send_cb(OnEspNowSend);
  espnow_started_ = true;
  status_.espnow_ready = true;

  SyncPairedPeerFromSettings();
  return true;
}

void NetService::StopEspNow()
{
  if (espnow_started_)
  {
    (void)esp_now_unregister_recv_cb();
    (void)esp_now_unregister_send_cb();
    (void)esp_now_deinit();
    espnow_started_ = false;
  }
  status_.espnow_ready = false;
}

void NetService::SyncPairedPeerFromSettings()
{
  const SettingsData s = facade_.GetSettings();
  status_.remote.paired = s.espnow_paired && !IsZeroBytes(s.espnow_peer_mac, 6U);
  if (status_.remote.paired)
  {
    status_.remote.mode = s.remote_estop_lease_required ? RemoteMode::ALWAYS_ON_ESTOP
                                                        : RemoteMode::PORTABLE_BUTTON;
    std::memcpy(status_.remote.peer_mac, s.espnow_peer_mac, 6U);
    std::memcpy(active_lmk_, s.espnow_lmk, sizeof(active_lmk_));
    if (espnow_started_)
    {
      (void)AddOrUpdatePeer(status_.remote.peer_mac, active_lmk_, true, 0U);
    }
    UpdateFastPeerMirror(true, status_.remote.peer_mac, status_.remote.session_id);
  }
  else
  {
    if (espnow_started_ && !IsZeroBytes(status_.remote.peer_mac, 6U))
    {
      (void)esp_now_del_peer(status_.remote.peer_mac);
    }
    status_.remote.mode = RemoteMode::NONE;
    status_.remote.last_rssi = 0;
    status_.remote.last_seq = 0;
    status_.remote.last_rx_ms = 0U;
    std::memset(status_.remote.peer_mac, 0, sizeof(status_.remote.peer_mac));
    std::memset(active_lmk_, 0, sizeof(active_lmk_));
    status_.remote.session_id = 0U;
    status_.remote.link_alive = false;
    replay_window_.Clear();
    last_on_ = {};
    UpdateFastPeerMirror(false, status_.remote.peer_mac, 0U);
  }
}

bool NetService::AddOrUpdatePeer(const uint8_t mac[6], const uint8_t lmk[16],
                                 bool encrypt, uint8_t channel)
{
  if (!espnow_started_)
  {
    return false;
  }
  esp_now_peer_info_t peer{};
  std::memcpy(peer.peer_addr, mac, 6U);
  peer.channel = channel;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = encrypt;
  if (encrypt && lmk != nullptr)
  {
    std::memcpy(peer.lmk, lmk, 16U);
  }
  if (esp_now_is_peer_exist(mac))
  {
    return esp_now_mod_peer(&peer) == ESP_OK;
  }
  return esp_now_add_peer(&peer) == ESP_OK;
}

bool NetService::SendEspNowFrame(const uint8_t mac[6], const espnow::Frame& frame)
{
  if (!espnow_started_ || mac == nullptr)
  {
    return false;
  }
  uint8_t wire[espnow::kWireFrameSize] = {};
  size_t wire_len = 0U;
  if (espnow::EncodeFrame(frame, wire, sizeof(wire), &wire_len) !=
      espnow::DecodeError::OK)
  {
    return false;
  }
  return esp_now_send(mac, wire, wire_len) == ESP_OK;
}

void NetService::SendStatusAck(const uint8_t mac[6], uint32_t ack_seq,
                               uint32_t request_id, CommandResult cmd_res)
{
  const PowerSnapshot snap = facade_.GetPowerSnapshot();
  espnow::StatusAckPayload ack{};
  ack.output_enabled = snap.output_enabled ? 1U : 0U;
  ack.power_state = static_cast<uint8_t>(snap.state);
  ack.fault_code = static_cast<uint8_t>(snap.fault.code);
  ack.cmd_result = static_cast<uint8_t>(cmd_res);
  ack.ack_seq = ack_seq;
  ack.request_id = request_id;
  ack.voltage_mv = static_cast<int32_t>(std::lround(snap.sample.bus_voltage_v * 1000.0f));
  ack.current_ma = static_cast<int32_t>(std::lround(snap.sample.current_a * 1000.0f));
  ack.power_mw = static_cast<int32_t>(std::lround(snap.sample.power_w * 1000.0f));

  const espnow::Frame f =
      espnow::BuildStatusAck(status_.remote.session_id, tx_seq_++, ack);
  (void)SendEspNowFrame(mac, f);
}

void NetService::UpdateFastPeerMirror(bool paired, const uint8_t mac[6],
                                      uint32_t session_id) noexcept
{
  fast_paired_.store(false, std::memory_order_release);
  fast_mac_lo_.store(PackMacLo(mac), std::memory_order_relaxed);
  fast_mac_hi_.store(PackMacHi(mac), std::memory_order_relaxed);
  fast_session_id_.store(session_id, std::memory_order_relaxed);
  fast_paired_.store(paired, std::memory_order_release);
}

void NetService::PublishStatusSnapshot()
{
  last_status_pub_ms_ = facade_.NowMs();
  facade_.PublishNetStatus(status_);
}

void NetService::HandleEspNowRxItem(const EspNowRxItem& item)
{
  const auto type = static_cast<espnow::MsgType>(item.frame.header.msg_type);
  if (type == espnow::MsgType::PAIR_REQ)
  {
    HandlePairReq(item);
    return;
  }

  if (!status_.remote.paired ||
      std::memcmp(item.src_mac, status_.remote.peer_mac, 6U) != 0)
  {
    return;
  }

  // If the host rebooted with persisted MAC+LMK, bind the first valid session after
  // pairing or reject mismatched sessions once active.
  if (!replay_window_.IsInitialized())
  {
    if (item.frame.header.session_id == 0U)
    {
      return;
    }
    status_.remote.session_id = item.frame.header.session_id;
    replay_window_.Reset(status_.remote.session_id);
    UpdateFastPeerMirror(true, status_.remote.peer_mac, status_.remote.session_id);
  }

  const espnow::ReplayResult replay = replay_window_.ValidateAndAdvance(
      item.frame.header.session_id, item.frame.header.seq);
  if (type == espnow::MsgType::ESTOP)
  {
    // Allow duplicate E-stop retransmissions within the same session (fail-safe
    // idempotent).
    if (replay != espnow::ReplayResult::OK &&
        replay != espnow::ReplayResult::REPLAY_DUPLICATE)
    {
      return;
    }
  }
  else if (replay != espnow::ReplayResult::OK)
  {
    return;
  }

  status_.remote.last_seq = item.frame.header.seq;
  status_.remote.last_rx_ms = item.rx_ms;
  status_.remote.last_rssi = item.rssi;
  status_.remote.link_alive = true;

  switch (type)
  {
    case espnow::MsgType::CMD_OUTPUT:
      HandleCmdOutput(item);
      break;
    case espnow::MsgType::HEARTBEAT:
      HandleHeartbeat(item);
      break;
    case espnow::MsgType::ESTOP:
      HandleEstop(item);
      break;
    default:
      break;
  }
  PublishStatusSnapshot();
}

void NetService::HandlePairReq(const EspNowRxItem& item)
{
  espnow::PairReqPayload req{};
  if (!espnow::ExtractPayload(item.frame, req))
  {
    return;
  }

  if (!status_.remote.pairing_active ||
      ToRemoteMode(static_cast<espnow::RemoteRole>(req.role)) == RemoteMode::NONE)
  {
    return;
  }

  uint32_t session_id = 0U;
  while (session_id == 0U)
  {
    session_id = esp_random();
  }
  uint8_t new_lmk[16] = {};
  esp_fill_random(new_lmk, sizeof(new_lmk));

  // Add peer unencrypted first so PAIR_ACK can be delivered to the unpaired remote.
  if (!AddOrUpdatePeer(item.src_mac, nullptr, false, 0U))
  {
    return;
  }

  const SettingsData cur = facade_.GetSettings();
  espnow::PairAckPayload ack{};
  ack.status = static_cast<uint8_t>(espnow::PairStatus::ACCEPTED);
  ack.wifi_channel = status_.channel;
  ack.lease_timeout_ms =
      static_cast<uint16_t>(cur.protection.remote_lease_timeout_ms > 60000U
                                ? 60000U
                                : cur.protection.remote_lease_timeout_ms);
  ack.assigned_session_id = session_id;
  std::memcpy(ack.lmk, new_lmk, sizeof(ack.lmk));

  const espnow::Frame ack_frame = espnow::BuildPairAck(session_id, tx_seq_++, ack);
  if (!SendEspNowFrame(item.src_mac, ack_frame))
  {
    return;
  }

  // Wait briefly for the plaintext PAIR_ACK to leave the Wi-Fi queue before enabling LMK.
  LibXR::Thread::Sleep(20);

  if (!AddOrUpdatePeer(item.src_mac, new_lmk, true, 0U))
  {
    return;
  }

  SettingsData next = cur;
  next.espnow_paired = true;
  next.remote_estop_lease_required =
      req.role == static_cast<uint8_t>(espnow::RemoteRole::ALWAYS_ON_ESTOP);
  std::memcpy(next.espnow_peer_mac, item.src_mac, 6U);
  std::memcpy(next.espnow_lmk, new_lmk, sizeof(next.espnow_lmk));
  const auto applied = facade_.UpdateSettings(next, CommandSource::SYSTEM);
  if (applied != CommandResult::OK && applied != CommandResult::REJECTED_STORAGE_ERR)
  {
    (void)esp_now_del_peer(item.src_mac);
    SyncPairedPeerFromSettings();
    return;
  }

  status_.remote.paired = true;
  status_.remote.pairing_active = false;
  status_.remote.mode = ToRemoteMode(static_cast<espnow::RemoteRole>(req.role));
  status_.remote.session_id = session_id;
  status_.remote.last_seq = 0U;
  status_.remote.last_rx_ms = item.rx_ms;
  status_.remote.last_rssi = item.rssi;
  status_.remote.link_alive = true;
  std::memcpy(status_.remote.peer_mac, item.src_mac, 6U);
  std::memcpy(active_lmk_, new_lmk, sizeof(active_lmk_));

  replay_window_.Reset(session_id);
  last_on_ = {};
  UpdateFastPeerMirror(true, item.src_mac, session_id);

  if (applied == CommandResult::REJECTED_STORAGE_ERR)
  {
    PublishStatusSnapshot();
    return;
  }
  AlarmEvent alarm{};
  alarm.type = AlarmEventType::PAIR_OK;
  alarm.timestamp_ms = facade_.NowMs();
  facade_.PostAlarmEvent(alarm);
  PublishStatusSnapshot();
}

void NetService::HandleCmdOutput(const EspNowRxItem& item)
{
  espnow::CmdOutputPayload cmd{};
  if (!espnow::ExtractPayload(item.frame, cmd))
  {
    return;
  }

  const auto action = static_cast<espnow::OutputAction>(cmd.action);
  const bool known_on = last_on_.Matches(item.frame.header.session_id, cmd.request_id);
  if (action == espnow::OutputAction::QUERY ||
      (action == espnow::OutputAction::ON &&
       (known_on || cmd.request_id != item.frame.header.seq)))
  {
    const bool receipt =
        (cmd.flags & espnow::kReceiptOnly) != 0 || action == espnow::OutputAction::ON;
    const auto result = !receipt ? CommandResult::OK
                                 : (known_on ? static_cast<CommandResult>(last_on_.result)
                                             : CommandResult::REJECTED_STALE_EPOCH);
    SendStatusAck(item.src_mac, item.frame.header.seq, cmd.request_id, result);
    return;
  }

  const bool req_enable = (cmd.enabled != 0U) && (action == espnow::OutputAction::ON);
  CommandResult res = CommandResult::OK;
  if (!req_enable)
  {
    facade_.RequestEmergencyOff(CommandSource::ESPNOW_REMOTE, cmd.request_id);
    ControlCommand ctrl{};
    ctrl.type = CommandType::SET_OUTPUT;
    ctrl.source = CommandSource::ESPNOW_REMOTE;
    ctrl.request_id = cmd.request_id;
    ctrl.timestamp_ms = facade_.NowMs();
    ctrl.enabled = false;
    res = facade_.SubmitCommand(ctrl);
  }
  else
  {
    ControlCommand ctrl{};
    ctrl.type = CommandType::SET_OUTPUT;
    ctrl.source = CommandSource::ESPNOW_REMOTE;
    ctrl.request_id = cmd.request_id;
    ctrl.expected_epoch = item.enable_epoch;
    ctrl.timestamp_ms = item.rx_ms;
    ctrl.enabled = true;
    res = facade_.SubmitCommand(ctrl);
    last_on_ = {item.frame.header.session_id, cmd.request_id, static_cast<uint8_t>(res)};
  }

  SendStatusAck(item.src_mac, item.frame.header.seq, cmd.request_id, res);
}

void NetService::HandleHeartbeat(const EspNowRxItem& item)
{
  espnow::HeartbeatPayload hb{};
  if (!espnow::ExtractPayload(item.frame, hb))
  {
    return;
  }

  const auto role = ToRemoteMode(static_cast<espnow::RemoteRole>(hb.role));
  if (role != RemoteMode::ALWAYS_ON_ESTOP ||
      status_.remote.mode != RemoteMode::ALWAYS_ON_ESTOP)
  {
    return;
  }
  ControlCommand cmd{};
  cmd.type =
      hb.estop_asserted ? CommandType::EMERGENCY_OFF : CommandType::REMOTE_HEARTBEAT;
  cmd.source = CommandSource::ESPNOW_REMOTE;
  cmd.request_id = item.frame.header.seq;
  cmd.timestamp_ms = item.rx_ms;
  const auto result = facade_.SubmitCommandAsync(cmd);

  if ((item.frame.header.flags & espnow::kFlagAckRequested) != 0U)
  {
    SendStatusAck(item.src_mac, item.frame.header.seq, item.frame.header.seq, result);
  }
}

void NetService::HandleEstop(const EspNowRxItem& item)
{
  espnow::EstopPayload estop{};
  if (!espnow::ExtractPayload(item.frame, estop))
  {
    return;
  }

  ControlCommand ctrl{};
  ctrl.type = CommandType::EMERGENCY_OFF;
  ctrl.source = CommandSource::ESPNOW_REMOTE;
  ctrl.request_id = estop.request_id;
  ctrl.timestamp_ms = facade_.NowMs();
  ctrl.param_u32 = static_cast<uint32_t>(FaultCode::REMOTE_ESTOP);
  const CommandResult res = facade_.SubmitCommand(ctrl);

  SendStatusAck(item.src_mac, item.frame.header.seq, estop.request_id, res);
}

// ============================================================================
// ESP-IDF Wi-Fi / IP / ESP-NOW callbacks: strictly validate + enqueue only!
// ============================================================================

void NetService::OnWifiEvent(void* arg, esp_event_base_t event_base, int32_t event_id,
                             void* event_data)
{
  auto* self = static_cast<NetService*>(arg);
  if (self == nullptr)
  {
    return;
  }
  WifiEventMsg msg{};
  msg.event_id = static_cast<uint32_t>(event_id);
  msg.is_ip_event = (event_base == IP_EVENT);
  if (msg.is_ip_event && event_id == IP_EVENT_STA_GOT_IP && event_data != nullptr)
  {
    const auto* got_ip = static_cast<const ip_event_got_ip_t*>(event_data);
    msg.ip_addr = got_ip->ip_info.ip.addr;
  }
  (void)self->wifi_event_queue_.Put(msg);
  self->WakeTask();
}

void NetService::OnEspNowRecv(const esp_now_recv_info_t* info, const uint8_t* data,
                              int data_len)
{
  NetService* self = active_instance_;
  if (self == nullptr || info == nullptr || info->src_addr == nullptr ||
      data == nullptr || data_len != static_cast<int>(espnow::kWireFrameSize))
  {
    return;
  }

  espnow::Frame frame{};
  if (espnow::DecodeFrame(data, static_cast<size_t>(data_len), frame) !=
      espnow::DecodeError::OK)
  {
    return;
  }

  // Preserve a stop even when either queue is full. Only the replay-checked
  // worker path may process a release or renew the lease.
  const auto kind = static_cast<espnow::MsgType>(frame.header.msg_type);
  espnow::HeartbeatPayload heartbeat{};
  const bool stop =
      kind == espnow::MsgType::ESTOP ||
      (kind == espnow::MsgType::HEARTBEAT && espnow::ExtractPayload(frame, heartbeat) &&
       heartbeat.estop_asserted != 0U);
  if (stop && self->fast_paired_.load(std::memory_order_acquire))
  {
    const uint32_t expected_session =
        self->fast_session_id_.load(std::memory_order_relaxed);
    if (PackMacLo(info->src_addr) == self->fast_mac_lo_.load(std::memory_order_relaxed) &&
        PackMacHi(info->src_addr) == self->fast_mac_hi_.load(std::memory_order_relaxed) &&
        frame.header.session_id != 0U &&
        (expected_session == 0U || frame.header.session_id == expected_session))
    {
      ControlCommand emergency{};
      emergency.type = CommandType::EMERGENCY_OFF;
      emergency.source = CommandSource::ESPNOW_REMOTE;
      emergency.request_id = frame.header.seq;
      (void)self->facade_.SubmitCommandAsync(emergency);
    }
  }

  EspNowRxItem item{};
  std::memcpy(item.src_mac, info->src_addr, 6U);
  item.rssi = (info->rx_ctrl != nullptr) ? static_cast<int8_t>(info->rx_ctrl->rssi) : 0;
  item.rx_ms = self->facade_.NowMs();
  if (frame.header.msg_type == static_cast<uint8_t>(espnow::MsgType::CMD_OUTPUT))
  {
    item.enable_epoch = self->facade_.GetPowerSnapshot().enable_epoch;
  }
  item.frame = frame;
  (void)self->espnow_rx_queue_.Put(item);
  self->WakeTask();
}

void NetService::OnEspNowSend(const esp_now_send_info_t* tx_info,
                              esp_now_send_status_t status)
{
  (void)tx_info;
  NetService* self = active_instance_;
  if (self == nullptr)
  {
    return;
  }
  if (status == ESP_NOW_SEND_SUCCESS)
  {
    self->tx_ok_count_.fetch_add(1U, std::memory_order_relaxed);
  }
  else
  {
    self->tx_fail_count_.fetch_add(1U, std::memory_order_relaxed);
  }
}

// ============================================================================
// HTTP REST API v1 Handlers
// ============================================================================

bool NetService::ReadHttpBody(httpd_req_t* req, char* buf, size_t cap, size_t& out_len)
{
  out_len = 0U;
  if (req == nullptr || buf == nullptr || cap == 0U)
  {
    return false;
  }
  if (req->content_len >= cap)
  {
    return false;
  }
  size_t received = 0U;
  while (received < req->content_len)
  {
    const int ret = httpd_req_recv(req, buf + received, req->content_len - received);
    if (ret <= 0)
    {
      if (ret == HTTPD_SOCK_ERR_TIMEOUT)
      {
        continue;
      }
      return false;
    }
    received += static_cast<size_t>(ret);
  }
  buf[received] = '\0';
  out_len = received;
  return true;
}

esp_err_t NetService::SendJsonResponse(httpd_req_t* req, HttpStatusInfo status,
                                       const char* json_body, size_t len)
{
  (void)httpd_resp_set_status(req, status.status_line);
  (void)httpd_resp_set_type(req, "application/json");
  (void)httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  SetCorsHeaders(req);
  return httpd_resp_send(req, json_body, static_cast<ssize_t>(len));
}

esp_err_t NetService::HandleHttpOptions(httpd_req_t* req)
{
  (void)httpd_resp_set_status(req, "204 No Content");
  SetCorsHeaders(req);
  (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Methods",
                           "GET, POST, PUT, OPTIONS");
  (void)httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type");
  (void)httpd_resp_set_hdr(req, "Access-Control-Max-Age", "86400");
  return httpd_resp_send(req, nullptr, 0);
}

esp_err_t NetService::HandleHttpIndex(httpd_req_t* req)
{
  (void)httpd_resp_set_type(req, kIndexHtmlContentType);
  (void)httpd_resp_set_hdr(req, "Content-Encoding", kIndexHtmlContentEncoding);
  (void)httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, reinterpret_cast<const char*>(kIndexHtmlGzip),
                         static_cast<ssize_t>(kIndexHtmlGzipLen));
}

esp_err_t NetService::SendFormattedJson(httpd_req_t* req, size_t len)
{
  if (!len)
  {
    static constexpr char kErr[] = "{\"error\":\"json formatting failed\"}";
    return SendJsonResponse(req, {500, "500 Internal Server Error"}, kErr,
                            sizeof(kErr) - 1U);
  }
  return SendJsonResponse(req, {200, "200 OK"}, http_json_scratch_, len);
}

esp_err_t NetService::HandleHttpGetStatus(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  const auto rotation = self->facade_.GetSettings().rotation;
  return self->SendFormattedJson(
      req, FormatHttpStatusJson(
               self->facade_.GetPowerSnapshot(), self->facade_.GetNetStatus(), rotation,
               self->http_json_scratch_, sizeof(self->http_json_scratch_)));
}

esp_err_t NetService::HandleHttpGetDiagnostics(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  const auto rotation = self->facade_.GetSettings().rotation;
  return self->SendFormattedJson(
      req, FormatDiagnosticsJson(self->facade_.NowMs(), self->facade_.GetDisplayStats(),
                                 rotation, 0U, false, self->http_json_scratch_,
                                 sizeof(self->http_json_scratch_)));
}

esp_err_t NetService::HandleHttpGetWaveform(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (self == nullptr)
  {
    return ESP_FAIL;
  }

  auto& wave = self->http_waveform_scratch_;
  self->facade_.GetWaveformSnapshot(wave);
  const size_t count =
      wave.count > WAVEFORM_BUCKET_COUNT ? WAVEFORM_BUCKET_COUNT : wave.count;
  unsigned valid_count = 0U;
  for (size_t i = 0U; i < count; ++i)
  {
    if (wave.buckets[i].valid)
    {
      ++valid_count;
    }
  }

  (void)httpd_resp_set_status(req, "200 OK");
  (void)httpd_resp_set_type(req, "application/json");
  (void)httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  SetCorsHeaders(req);

  // Coalesce waveform rows instead of sending 120 tiny HTTP chunks per poll.
  auto& chunk = self->http_json_scratch_;
  int n = std::snprintf(chunk, sizeof(chunk),
                        "{\"version\":%u,\"seq\":%u,\"bucket_span_ms\":%u,"
                        "\"count\":%u,\"buckets\":[",
                        static_cast<unsigned>(APP_PROTOCOL_VERSION),
                        static_cast<unsigned>(wave.seq),
                        static_cast<unsigned>(wave.bucket_span_ms), valid_count);
  if (n <= 0 || static_cast<size_t>(n) >= sizeof(chunk)) return ESP_FAIL;
  size_t used = static_cast<size_t>(n);

  const auto finite_or_zero = [](float v) noexcept
  { return std::isfinite(v) ? static_cast<double>(v) : 0.0; };
  const char* separator = "";
  for (size_t i = 0U; i < count; ++i)
  {
    const auto& bucket = wave.buckets[i];
    if (!bucket.valid)
    {
      continue;
    }
    if (used + 320U > sizeof(chunk))
    {
      if (httpd_resp_send_chunk(req, chunk, used) != ESP_OK) return ESP_FAIL;
      used = 0;
    }
    n = std::snprintf(
        chunk + used, sizeof(chunk) - used, "%s[%u,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f]",
        separator, static_cast<unsigned>(bucket.timestamp_ms),
        finite_or_zero(bucket.min_voltage_v), finite_or_zero(bucket.max_voltage_v),
        finite_or_zero(bucket.min_current_a), finite_or_zero(bucket.max_current_a),
        finite_or_zero(bucket.min_power_w), finite_or_zero(bucket.max_power_w));
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(chunk) - used) return ESP_FAIL;
    used += static_cast<size_t>(n);
    separator = ",";
  }
  if (used + 2U > sizeof(chunk)) return ESP_FAIL;
  chunk[used++] = ']';
  chunk[used++] = '}';
  if (httpd_resp_send_chunk(req, chunk, used) != ESP_OK) return ESP_FAIL;
  return httpd_resp_sendstr_chunk(req, nullptr);
}

esp_err_t NetService::HandleHttpPutOutput(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (self == nullptr)
  {
    return ESP_FAIL;
  }

  char body[kMaxHttpBodyBytes] = {};
  size_t body_len = 0U;
  if (!ReadHttpBody(req, body, sizeof(body), body_len) ||
      !json::HasValidObjectBraces(body, body_len))
  {
    static constexpr char kErr[] = "{\"error\":\"invalid json body\"}";
    return SendJsonResponse(req, {400, "400 Bad Request"}, kErr, sizeof(kErr) - 1U);
  }

  bool enabled = false;
  if (!json::ExtractBool(body, body_len, "enabled", enabled))
  {
    static constexpr char kErr[] = "{\"error\":\"missing boolean enabled\"}";
    return SendJsonResponse(req, {400, "400 Bad Request"}, kErr, sizeof(kErr) - 1U);
  }

  uint32_t request_id = 0U;
  (void)json::ExtractUint32(body, body_len, "request_id", request_id);

  CommandResult res = CommandResult::OK;
  if (!enabled)
  {
    self->facade_.RequestEmergencyOff(CommandSource::HTTP_API, request_id);
    ControlCommand ctrl{};
    ctrl.type = CommandType::SET_OUTPUT;
    ctrl.source = CommandSource::HTTP_API;
    ctrl.request_id = request_id;
    ctrl.timestamp_ms = self->facade_.NowMs();
    ctrl.enabled = false;
    res = self->facade_.SubmitCommand(ctrl);
  }
  else
  {
    const PowerSnapshot before = self->facade_.GetPowerSnapshot();
    ControlCommand ctrl{};
    ctrl.type = CommandType::SET_OUTPUT;
    ctrl.source = CommandSource::HTTP_API;
    ctrl.request_id = request_id;
    ctrl.expected_epoch = before.enable_epoch;
    ctrl.timestamp_ms = self->facade_.NowMs();
    ctrl.enabled = true;
    res = self->facade_.SubmitCommand(ctrl);
  }

  const PowerSnapshot after = self->facade_.GetPowerSnapshot();
  char out[256] = {};
  const int n = std::snprintf(
      out, sizeof(out),
      "{\"version\":%u,\"request_id\":%u,\"result\":\"%s\",\"output_enabled\":%s,"
      "\"state\":\"%s\",\"fault\":\"%s\",\"enable_epoch\":%u}",
      static_cast<unsigned>(APP_PROTOCOL_VERSION), static_cast<unsigned>(request_id),
      ToString(res), after.output_enabled ? "true" : "false", ToString(after.state),
      ToString(after.fault.code), static_cast<unsigned>(after.enable_epoch));

  return SendJsonResponse(req, HttpStatusFromCommandResult(res), out,
                          SafeSnprintfLen(n, sizeof(out)));
}

esp_err_t NetService::HandleHttpPostFaultClear(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (self == nullptr)
  {
    return ESP_FAIL;
  }

  uint32_t request_id = 0U;
  char body[kMaxHttpBodyBytes] = {};
  size_t body_len = 0U;
  if (req->content_len > 0U)
  {
    if (!ReadHttpBody(req, body, sizeof(body), body_len))
    {
      static constexpr char kErr[] = "{\"error\":\"invalid body\"}";
      return SendJsonResponse(req, {400, "400 Bad Request"}, kErr, sizeof(kErr) - 1U);
    }
    (void)json::ExtractUint32(body, body_len, "request_id", request_id);
  }

  ControlCommand ctrl{};
  ctrl.type = CommandType::CLEAR_FAULT;
  ctrl.source = CommandSource::HTTP_API;
  ctrl.request_id = request_id;
  ctrl.timestamp_ms = self->facade_.NowMs();
  ctrl.local_confirmed = false;
  const CommandResult res = self->facade_.SubmitCommand(ctrl);

  const PowerSnapshot after = self->facade_.GetPowerSnapshot();
  char out[256] = {};
  const int n = std::snprintf(
      out, sizeof(out),
      "{\"version\":%u,\"request_id\":%u,\"result\":\"%s\",\"state\":\"%s\","
      "\"fault\":\"%s\",\"output_enabled\":%s}",
      static_cast<unsigned>(APP_PROTOCOL_VERSION), static_cast<unsigned>(request_id),
      ToString(res), ToString(after.state), ToString(after.fault.code),
      after.output_enabled ? "true" : "false");

  return SendJsonResponse(req, HttpStatusFromCommandResult(res), out,
                          SafeSnprintfLen(n, sizeof(out)));
}

esp_err_t NetService::HandleHttpPostEnergyReset(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (self == nullptr)
  {
    return ESP_FAIL;
  }

  uint32_t request_id = 0U;
  if (req->content_len > 0U)
  {
    char body[kMaxHttpBodyBytes];
    size_t body_len = 0U;
    const char* begin = nullptr;
    const char* end = nullptr;
    if (!ReadHttpBody(req, body, sizeof(body), body_len) ||
        !json::HasValidObjectBraces(body, body_len) ||
        (json::FindValue(body, body_len, "request_id", begin, end) &&
         !json::ExtractUint32(body, body_len, "request_id", request_id)))
    {
      static constexpr char kErr[] = "{\"error\":\"invalid reset request\"}";
      return SendJsonResponse(req, {400, "400 Bad Request"}, kErr, sizeof(kErr) - 1U);
    }
  }

  const CommandResult res = self->facade_.ResetEnergy(CommandSource::HTTP_API);
  char out[128];
  const int n = std::snprintf(out, sizeof(out),
                              "{\"version\":%u,\"request_id\":%u,\"result\":\"%s\"}",
                              static_cast<unsigned>(APP_PROTOCOL_VERSION),
                              static_cast<unsigned>(request_id), ToString(res));
  return SendJsonResponse(req, HttpStatusFromCommandResult(res), out,
                          SafeSnprintfLen(n, sizeof(out)));
}

esp_err_t NetService::HandleHttpGetSettings(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  return self->SendFormattedJson(
      req, FormatHttpSettingsJson(self->facade_.GetSettings(), self->http_json_scratch_,
                                  sizeof(self->http_json_scratch_)));
}

esp_err_t NetService::SendCommandResult(httpd_req_t* req, uint32_t request_id,
                                        CommandResult res)
{
  char out[160] = {};
  json::Writer json_out(out, sizeof(out));
  json_out.Append("{\"version\":%u,\"request_id\":%u,\"result\":\"%s\"}",
                  static_cast<unsigned>(APP_PROTOCOL_VERSION),
                  static_cast<unsigned>(request_id), ToString(res));
  return SendJsonResponse(req, HttpStatusFromCommandResult(res), out, json_out.Size());
}

esp_err_t NetService::HandleHttpPostDisplay(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  auto* body = self->http_json_scratch_;
  size_t len = 0;
  if (!ReadHttpBody(req, body, kMaxHttpBodyBytes + 1U, len) ||
      !json::HasValidObjectBraces(body, len))
    return SendCommandResult(req, 0, CommandResult::REJECTED_INVALID_ARG);
  uint32_t id = 0;
  (void)json::ExtractUint32(body, len, "request_id", id);
  char action[16] = {};
  if (!json::ExtractString(body, len, "action", action, sizeof(action)))
    return SendCommandResult(req, id, CommandResult::REJECTED_INVALID_ARG);
  return SendCommandResult(
      req, id, ExecuteDisplayAction(action, self->facade_, CommandSource::HTTP_API));
}

esp_err_t NetService::HandleHttpPostRemotePair(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  auto* body = self->http_json_scratch_;
  size_t len = 0;
  if (!ReadHttpBody(req, body, kMaxHttpBodyBytes + 1U, len) ||
      !json::HasValidObjectBraces(body, len))
    return SendCommandResult(req, 0, CommandResult::REJECTED_INVALID_ARG);
  ParsedCommand cmd{};
  (void)json::ExtractUint32(body, len, "request_id", cmd.request_id);
  ParsePairJson(body, len, cmd);
  if (cmd.kind != ParsedCmdKind::PAIR_SET)
    return SendCommandResult(req, cmd.request_id, CommandResult::REJECTED_INVALID_ARG);
  constexpr auto source = CommandSource::HTTP_API;
  const auto result = cmd.clear_peer
                          ? ForgetPairedRemote(self->facade_, source)
                          : self->facade_.RequestEspNowPairing(cmd.pair_enable, source);
  return SendCommandResult(req, cmd.request_id, result);
}

esp_err_t NetService::HandleHttpPutSettings(httpd_req_t* req)
{
  return HandleHttpConfig(req, false);
}

esp_err_t NetService::HandleHttpPostWifi(httpd_req_t* req)
{
  return HandleHttpConfig(req, true);
}

esp_err_t NetService::HandleHttpConfig(httpd_req_t* req, bool wifi_only)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  auto* body = self->http_json_scratch_;
  size_t len = 0;
  if (!ReadHttpBody(req, body, kMaxHttpBodyBytes + 1U, len) ||
      !json::HasValidObjectBraces(body, len))
    return SendCommandResult(req, 0, CommandResult::REJECTED_INVALID_ARG);
  ParsedCommand cmd{};
  (void)json::ExtractUint32(body, len, "request_id", cmd.request_id);
  ParseConfigJson(body, len, wifi_only, cmd);
  std::memset(body, 0, len);  // Discard any password fields before reusing this buffer.
  if (cmd.kind != ParsedCmdKind::CFG_SET && cmd.kind != ParsedCmdKind::WIFI_SET)
    return SendCommandResult(req, cmd.request_id, CommandResult::REJECTED_INVALID_ARG);
  WifiRequest request{};
  const auto res = ApplyConfig(cmd, self->facade_, CommandSource::HTTP_API, request);
  const esp_err_t sent = SendCommandResult(req, cmd.request_id, res);
  if (sent == ESP_OK && res == CommandResult::OK && request.pending)
  {
    (void)self->RequestWifiEnable(request.enable, request.mode, 150U);
  }
  return sent;
}

esp_err_t NetService::HandleHttpMonitorHistory(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  auto& body = self->http_json_scratch_;
  size_t len = 0;
  if (!ReadHttpBody(req, body, kMaxHttpBodyBytes + 1U, len) ||
      !json::HasValidObjectBraces(body, len))
    return SendCommandResult(req, 0, CommandResult::REJECTED_INVALID_ARG);
  uint32_t id = 0;
  (void)json::ExtractUint32(body, len, "request_id", id);
  const auto n = FormatMonitorHistory(self->facade_, body, len, id, body, sizeof(body));
  if (!n) return SendCommandResult(req, id, CommandResult::REJECTED_INVALID_ARG);
  return self->SendFormattedJson(req, n);
}

esp_err_t NetService::HandleHttpPostMonitor(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  auto* body = self->http_json_scratch_;
  size_t len = 0;
  ControlCommand cmd{};
  cmd.source = CommandSource::HTTP_API;
  if (!ReadHttpBody(req, body, kMaxHttpBodyBytes + 1U, len) ||
      !json::HasValidObjectBraces(body, len) || !ParseMonitor(body, len, cmd))
    return SendCommandResult(req, 0, CommandResult::REJECTED_INVALID_ARG);
  (void)json::ExtractUint32(body, len, "request_id", cmd.request_id);
  return SendCommandResult(req, cmd.request_id, self->facade_.SubmitCommand(cmd));
}

esp_err_t NetService::HandleHttpPostCalibrate(httpd_req_t* req)
{
  auto* self = static_cast<NetService*>(req->user_ctx);
  if (!self) return ESP_FAIL;
  auto* body = self->http_json_scratch_;
  size_t len = 0;
  if (!ReadHttpBody(req, body, kMaxHttpBodyBytes + 1U, len) ||
      !json::HasValidObjectBraces(body, len))
    return SendCommandResult(req, 0, CommandResult::REJECTED_INVALID_ARG);
  ParsedCommand cmd{};
  (void)json::ExtractUint32(body, len, "request_id", cmd.request_id);
  ParseCalibration(body, len, cmd);
  return SendCommandResult(req, cmd.request_id,
                           ApplyCalibration(cmd, self->facade_, CommandSource::HTTP_API));
}

#endif  // defined(ESP_PLATFORM)

}  // namespace power_meter::comms
