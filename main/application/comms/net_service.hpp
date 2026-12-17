#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "app_types.hpp"
#include "comms/espnow_protocol.hpp"

#if defined(ESP_PLATFORM)
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "libxr.hpp"
#include "semaphore.hpp"
#include "thread.hpp"
#endif

namespace power_meter::comms
{

/// @brief HTTP 响应状态码映射结果 / HTTP status mapping for CommandResult.
struct HttpStatusInfo
{
  int code = 200;
  const char* status_line = "200 OK";
};

/// @brief 将 PowerControl 权威执行结果映射为 REST v1 HTTP 状态码。
///        Map authoritative CommandResult to HTTP REST v1 status code
///        (200/400/403/409/503).
[[nodiscard]] constexpr HttpStatusInfo HttpStatusFromCommandResult(
    CommandResult res) noexcept
{
  switch (res)
  {
    case CommandResult::OK:
      return {200, "200 OK"};
    case CommandResult::REJECTED_INVALID_ARG:
      return {400, "400 Bad Request"};
    case CommandResult::REJECTED_FORBIDDEN:
    case CommandResult::REJECTED_LOCAL_CONFIRM_REQ:
      return {403, "403 Forbidden"};
    case CommandResult::REJECTED_FAULT_LATCHED:
    case CommandResult::REJECTED_FAULT_ACTIVE:
    case CommandResult::REJECTED_STALE_EPOCH:
      return {409, "409 Conflict"};
    case CommandResult::REJECTED_RATE_LIMITED:
    case CommandResult::REJECTED_NOT_READY:
    case CommandResult::REJECTED_QUEUE_FULL:
    case CommandResult::REJECTED_TIMEOUT:
    case CommandResult::REJECTED_STORAGE_ERR:
    default:
      return {503, "503 Service Unavailable"};
  }
}

size_t FormatHttpStatusJson(const PowerSnapshot& snap, const NetStatus& net,
                            DisplayRotation rotation, char* out_buf,
                            size_t out_cap) noexcept;
size_t FormatHttpSettingsJson(const SettingsData& s, char* out_buf,
                              size_t out_cap) noexcept;
size_t FormatDiagnosticsJson(uint32_t uptime_ms, const DisplayStats& d,
                             DisplayRotation rotation, uint32_t request_id,
                             bool include_usb_envelope, char* out_buf,
                             size_t out_cap) noexcept;
CommandResult ExecuteDisplayAction(const char* action, IAppFacade& facade,
                                   CommandSource source) noexcept;
CommandResult ForgetPairedRemote(IAppFacade& facade, CommandSource source) noexcept;

/// @brief LOW 优先级 Wi-Fi / HTTP REST v1 / ESP-NOW v1 网络服务（默认离线）。
///        LOW-priority Wi-Fi, HTTP REST v1, and encrypted ESP-NOW v1 service (offline by
///        default until explicitly enabled locally).
class NetService
{
 public:
  static constexpr uint32_t kDefaultPairingWindowMs = 30000U;
  static constexpr uint32_t kDefaultRemoteLinkTimeoutMs = 3000U;
  static constexpr size_t kMaxHttpBodyBytes = 512U;

  explicit NetService(IAppFacade& facade) noexcept;
  ~NetService() = default;

  NetService(const NetService&) = delete;
  NetService& operator=(const NetService&) = delete;

#if defined(ESP_PLATFORM)
  /// @brief 启动网络服务后台任务（默认保持离线直到收到启用请求）。
  ///        Start the LOW-priority NetService task (stays offline until enabled).
  void Start(uint32_t stack_bytes = 4096U,
             LibXR::Thread::Priority priority = LibXR::Thread::Priority::LOW);
#endif

  /// @brief 非阻塞请求开启/关闭 Wi-Fi 与 HTTP 服务 / Non-blocking Wi-Fi mode request.
  CommandResult RequestWifiEnable(bool enable, WifiMode mode,
                                  uint32_t delay_ms = 0U) noexcept;

  /// @brief 非阻塞请求开启/关闭 ESP-NOW 配对窗口 / Non-blocking ESP-NOW pairing request.
  CommandResult RequestEspNowPairing(
      bool enable, uint32_t window_ms = kDefaultPairingWindowMs) noexcept;

  /// @brief 通知网络服务配置已变更（例如信道或配对信息） / Notify settings updated.
  void NotifySettingsChanged() noexcept;

  [[nodiscard]] bool IsRunning() const noexcept
  {
    return running_.load(std::memory_order_acquire);
  }

 private:
  enum class NetCtrlKind : uint8_t
  {
    WIFI_SET = 1,
    PAIR_SET = 2,
    RELOAD_SETTINGS = 3,
  };

  struct NetCtrlMsg
  {
    NetCtrlKind kind = NetCtrlKind::RELOAD_SETTINGS;
    bool enable = false;
    WifiMode wifi_mode = WifiMode::OFF;
    uint32_t param_ms = 0U;
  };

  struct EspNowRxItem
  {
    uint8_t src_mac[6] = {};
    int8_t rssi = 0;
    uint32_t rx_ms = 0U;
    uint32_t enable_epoch = 0U;
    espnow::Frame frame{};
  };

  struct WifiEventMsg
  {
    uint32_t event_id = 0U;
    bool is_ip_event = false;
    uint32_t ip_addr = 0U;
  };

  IAppFacade& facade_;
  std::atomic<bool> started_{false};
  std::atomic<bool> running_{false};

  AtomicSlotQueue<NetCtrlMsg, 8U> ctrl_queue_{};
  AtomicSlotQueue<EspNowRxItem, 16U> espnow_rx_queue_{};
  AtomicSlotQueue<WifiEventMsg, 16U> wifi_event_queue_{};

  espnow::ReplayWindow replay_window_{};
  espnow::OutputReceipt last_on_{};
  std::atomic<bool> settings_changed_{false};

  // Fast-path lock-free mirror of paired peer for sub-ms E-stop notification from Wi-Fi
  // RX callback.
  std::atomic<bool> fast_paired_{false};
  std::atomic<uint32_t> fast_session_id_{0U};
  std::atomic<uint32_t> fast_mac_lo_{0U};
  std::atomic<uint16_t> fast_mac_hi_{0U};

  std::atomic<uint32_t> tx_ok_count_{0U};
  std::atomic<uint32_t> tx_fail_count_{0U};

#if defined(ESP_PLATFORM)
  static NetService* active_instance_;

  static void TaskEntry(NetService* self);
  void RunLoop();
  void WakeTask() noexcept;

  void HandleCtrlMsg(const NetCtrlMsg& msg);
  void HandleWifiEventMsg(const WifiEventMsg& msg);
  void HandleEspNowRxItem(const EspNowRxItem& item);
  void HandlePairReq(const EspNowRxItem& item);
  void HandleCmdOutput(const EspNowRxItem& item);
  void HandleHeartbeat(const EspNowRxItem& item);
  void HandleEstop(const EspNowRxItem& item);

  bool EnsureRadioStackInitialized();
  bool ConfigureWifiAndHttp(bool enable, WifiMode mode);
  bool StartHttpServer();
  void StopHttpServer();
  bool StartEspNow();
  void StopEspNow();
  void SyncPairedPeerFromSettings();
  bool AddOrUpdatePeer(const uint8_t mac[6], const uint8_t lmk[16], bool encrypt,
                       uint8_t channel);
  bool SendEspNowFrame(const uint8_t mac[6], const espnow::Frame& frame);
  void SendStatusAck(const uint8_t mac[6], uint32_t ack_seq, uint32_t request_id,
                     CommandResult cmd_res);
  void UpdateFastPeerMirror(bool paired, const uint8_t mac[6],
                            uint32_t session_id) noexcept;
  void PublishStatusSnapshot();

  // ESP-IDF Wi-Fi / IP / ESP-NOW callbacks (strictly validate + enqueue only).
  static void OnWifiEvent(void* arg, esp_event_base_t event_base, int32_t event_id,
                          void* event_data);
  static void OnEspNowRecv(const esp_now_recv_info_t* info, const uint8_t* data,
                           int data_len);
  static void OnEspNowSend(const esp_now_send_info_t* tx_info,
                           esp_now_send_status_t status);

  // HTTP REST v1 handlers.
  static esp_err_t HandleHttpIndex(httpd_req_t* req);
  static esp_err_t HandleHttpOptions(httpd_req_t* req);
  static esp_err_t HandleHttpGetStatus(httpd_req_t* req);
  static esp_err_t HandleHttpGetDiagnostics(httpd_req_t* req);
  static esp_err_t HandleHttpPostDisplay(httpd_req_t* req);
  static esp_err_t HandleHttpPostWifi(httpd_req_t* req);
  static esp_err_t HandleHttpPostRemotePair(httpd_req_t* req);
  static esp_err_t HandleHttpConfig(httpd_req_t* req, bool wifi_only);
  esp_err_t SendFormattedJson(httpd_req_t* req, size_t len);
  static esp_err_t SendCommandResult(httpd_req_t* req, uint32_t request_id,
                                     CommandResult res);
  static esp_err_t HandleHttpGetWaveform(httpd_req_t* req);
  static esp_err_t HandleHttpPutOutput(httpd_req_t* req);
  static esp_err_t HandleHttpPostFaultClear(httpd_req_t* req);
  static esp_err_t HandleHttpPostEnergyReset(httpd_req_t* req);
  static esp_err_t HandleHttpGetSettings(httpd_req_t* req);
  static esp_err_t HandleHttpPutSettings(httpd_req_t* req);
  static esp_err_t HandleHttpPostCalibrate(httpd_req_t* req);
  static bool ReadHttpBody(httpd_req_t* req, char* buf, size_t cap, size_t& out_len);
  static esp_err_t SendJsonResponse(httpd_req_t* req, HttpStatusInfo status,
                                    const char* json_body, size_t len);

  LibXR::Thread thread_{};
  LibXR::Semaphore wake_sem_{0};

  bool stack_inited_ = false;
  bool wifi_started_ = false;
  bool espnow_started_ = false;
  esp_netif_t* netif_ap_ = nullptr;
  esp_netif_t* netif_sta_ = nullptr;
  httpd_handle_t httpd_ = nullptr;
  WaveformSnapshot http_waveform_scratch_{};
  // One httpd task dispatches handlers serially. Never use this from RunLoop.
  char http_json_scratch_[1536] = {};
  bool pending_wifi_reconfig_ = false;
  bool pending_wifi_enable_ = false;
  WifiMode pending_wifi_mode_ = WifiMode::OFF;
  uint32_t pending_wifi_at_ms_ = 0U;
  esp_event_handler_instance_t wifi_evt_handle_ = nullptr;
  esp_event_handler_instance_t ip_evt_handle_ = nullptr;

  NetStatus status_{};
  uint32_t pairing_deadline_ms_ = 0U;
  uint32_t tx_seq_ = 1U;
  uint32_t last_status_pub_ms_ = 0U;
  uint8_t active_lmk_[16] = {};
#endif
};

}  // namespace power_meter::comms
