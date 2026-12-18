#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "app_types.hpp"

#if !defined(POWER_METER_NO_LIBXR) && (defined(ESP_PLATFORM) || __has_include("uart.hpp"))
#define POWER_METER_HAS_LIBXR_UART 1
#include "libxr.hpp"
#include "semaphore.hpp"
#include "thread.hpp"
#include "uart.hpp"
#else
#define POWER_METER_HAS_LIBXR_UART 0
#endif

namespace power_meter::comms
{

/// @brief 零堆轻量级 JSON 对象字段提取工具（供 USB JSON-line 与 HTTP REST v1 共用）。
///        Zero-heap minimal JSON object field extractor shared by UsbConsole and
///        NetService.
namespace json
{

size_t EscapeString(const char* src, char* dst, size_t dst_cap) noexcept;
void FormatMacString(const uint8_t mac[6], char out[18]) noexcept;
bool ValidateWifiCredentials(const char* ssid, bool allow_empty_ssid,
                             const char* pass) noexcept;
constexpr uint32_t RotationDegrees(DisplayRotation rot) noexcept
{
  return rot == DisplayRotation::DEG_270 ? 270U : 90U;
}

constexpr const char* Bool(bool value) noexcept { return value ? "true" : "false"; }

// A failed append invalidates the whole response, including any earlier sections.
class Writer
{
 public:
  Writer(char* out, size_t cap) noexcept : out_(out), cap_(out ? cap : 0U) {}
  void Append(const char* format, ...) noexcept
#if defined(__GNUC__)
      __attribute__((format(printf, 2, 3)))
#endif
      ;
  void AppendMonitor(const MonitorSession& session) noexcept;
  void AppendNetwork(const NetStatus& net) noexcept;
  void AppendCredentials(const SettingsData& s) noexcept;
  void AppendSettings(const SettingsData& s) noexcept;
  size_t Size() const noexcept { return cap_ ? used_ : 0U; }

 private:
  char* out_;
  size_t cap_;
  size_t used_ = 0U;
};

// Keep extreme values round-trippable and non-finite telemetry valid JSON.
template <typename T>
struct StatusNumber
{
  static constexpr int kDigits = std::numeric_limits<T>::max_digits10;
  char text[kDigits + 10];

  StatusNumber(T value, int decimals) noexcept
  {
    if (!std::isfinite(value))
    {
      std::strcpy(text, "null");
    }
    else if (std::fabs(value) >= 1e10)
    {
      std::snprintf(text, sizeof(text), "%.*e", kDigits - 1, static_cast<double>(value));
    }
    else
    {
      std::snprintf(text, sizeof(text), "%.*f", decimals, static_cast<double>(value));
    }
  }
};

inline bool IsWs(char c) noexcept
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline const char* SkipWs(const char* p, const char* end) noexcept
{
  while (p < end && IsWs(*p))
  {
    ++p;
  }
  return p;
}

/// @brief 在扁平 JSON 对象中查找键对应的原始值区间（不跨嵌套对象）。
///        Locate the raw value span for `key` in a JSON object body.
inline bool FindValue(const char* buf, size_t len, const char* key,
                      const char*& val_begin, const char*& val_end) noexcept
{
  if (buf == nullptr || key == nullptr || len == 0U)
  {
    return false;
  }
  const size_t key_len = std::strlen(key);
  const char* p = SkipWs(buf, buf + len);
  const char* const end = buf + len;
  if (p >= end || *p != '{')
  {
    return false;
  }
  ++p;

  while (p < end)
  {
    p = SkipWs(p, end);
    if (p >= end || *p == '}')
    {
      return false;
    }
    if (*p != '"')
    {
      return false;
    }
    ++p;
    const char* k_start = p;
    while (p < end && *p != '"')
    {
      if (*p == '\\' && (p + 1) < end)
      {
        p += 2;
      }
      else
      {
        ++p;
      }
    }
    if (p >= end || *p != '"')
    {
      return false;
    }
    const size_t k_size = static_cast<size_t>(p - k_start);
    ++p;  // closing quote

    p = SkipWs(p, end);
    if (p >= end || *p != ':')
    {
      return false;
    }
    ++p;
    p = SkipWs(p, end);
    if (p >= end)
    {
      return false;
    }

    const char* v_start = p;
    const char* v_stop = p;
    if (*p == '"')
    {
      ++p;
      while (p < end && *p != '"')
      {
        if (*p == '\\' && (p + 1) < end)
        {
          p += 2;
        }
        else
        {
          ++p;
        }
      }
      if (p >= end || *p != '"')
      {
        return false;
      }
      ++p;
      v_stop = p;
    }
    else if (*p == '{' || *p == '[')
    {
      const char open_ch = *p;
      const char close_ch = (open_ch == '{') ? '}' : ']';
      int depth = 1;
      ++p;
      bool in_str = false;
      while (p < end && depth > 0)
      {
        if (*p == '"' && !in_str)
        {
          in_str = true;
        }
        else if (in_str)
        {
          if (*p == '\\' && (p + 1) < end)
          {
            ++p;
          }
          else if (*p == '"')
          {
            in_str = false;
          }
        }
        else if (*p == open_ch)
        {
          ++depth;
        }
        else if (*p == close_ch)
        {
          --depth;
        }
        ++p;
      }
      if (depth != 0)
      {
        return false;
      }
      v_stop = p;
    }
    else
    {
      while (p < end && *p != ',' && *p != '}' && !IsWs(*p))
      {
        ++p;
      }
      v_stop = p;
    }

    if (k_size == key_len && std::memcmp(k_start, key, key_len) == 0)
    {
      val_begin = v_start;
      val_end = v_stop;
      return true;
    }

    p = SkipWs(p, end);
    if (p < end && *p == ',')
    {
      ++p;
      continue;
    }
    return false;
  }
  return false;
}

inline bool HasValidObjectBraces(const char* buf, size_t len) noexcept
{
  if (buf == nullptr || len < 2U)
  {
    return false;
  }
  const char* p = SkipWs(buf, buf + len);
  const char* end = buf + len;
  while (end > p && IsWs(*(end - 1)))
  {
    --end;
  }
  return (p < end && *p == '{' && *(end - 1) == '}');
}

inline bool HasField(const char* buf, size_t len, const char* key) noexcept
{
  const char *begin = nullptr, *end = nullptr;
  return FindValue(buf, len, key, begin, end);
}

inline bool ExtractBool(const char* buf, size_t len, const char* key, bool& out) noexcept
{
  const char* vb = nullptr;
  const char* ve = nullptr;
  if (!FindValue(buf, len, key, vb, ve))
  {
    return false;
  }
  const size_t n = static_cast<size_t>(ve - vb);
  if (n == 4U && std::memcmp(vb, "true", 4U) == 0)
  {
    out = true;
    return true;
  }
  if (n == 5U && std::memcmp(vb, "false", 5U) == 0)
  {
    out = false;
    return true;
  }
  return false;
}

inline bool ExtractUint32(const char* buf, size_t len, const char* key,
                          uint32_t& out) noexcept
{
  const char* vb = nullptr;
  const char* ve = nullptr;
  if (!FindValue(buf, len, key, vb, ve) || vb >= ve)
  {
    return false;
  }
  if (*vb == '-' || *vb == '+')
  {
    return false;
  }
  uint64_t acc = 0U;
  for (const char* p = vb; p < ve; ++p)
  {
    if (*p < '0' || *p > '9')
    {
      return false;
    }
    acc = acc * 10U + static_cast<uint64_t>(*p - '0');
    if (acc > 0xFFFFFFFFULL)
    {
      return false;
    }
  }
  out = static_cast<uint32_t>(acc);
  return true;
}

inline bool ExtractFloat(const char* buf, size_t len, const char* key,
                         float& out) noexcept
{
  const char* vb = nullptr;
  const char* ve = nullptr;
  if (!FindValue(buf, len, key, vb, ve) || vb >= ve)
  {
    return false;
  }
  const size_t n = static_cast<size_t>(ve - vb);
  if (n >= 48U)
  {
    return false;
  }
  char tmp[48] = {};
  std::memcpy(tmp, vb, n);
  tmp[n] = '\0';
  char* endptr = nullptr;
  const float val = std::strtof(tmp, &endptr);
  if (endptr != tmp + n || !std::isfinite(val))
  {
    return false;
  }
  out = val;
  return true;
}

// The input cursor starts at the 'u' and ends on the last hex digit.
bool DecodeUnicodeEscape(const char*& p, const char* stop, char* out, size_t cap,
                         size_t& used) noexcept;

inline bool ExtractString(const char* buf, size_t len, const char* key, char* out,
                          size_t out_cap) noexcept
{
  if (out == nullptr || out_cap == 0U)
  {
    return false;
  }
  const char* vb = nullptr;
  const char* ve = nullptr;
  if (!FindValue(buf, len, key, vb, ve))
  {
    return false;
  }
  if ((ve - vb) < 2 || *vb != '"' || *(ve - 1) != '"')
  {
    return false;
  }
  const char* p = vb + 1;
  const char* const stop = ve - 1;
  size_t w = 0U;
  while (p < stop)
  {
    if (w + 1U >= out_cap)
    {
      return false;
    }
    if (*p == '\\' && (p + 1) < stop)
    {
      ++p;
      switch (*p)
      {
        case '"':
        case '\\':
        case '/':
          out[w++] = *p;
          break;
        case 'b':
          out[w++] = '\b';
          break;
        case 'f':
          out[w++] = '\f';
          break;
        case 'n':
          out[w++] = '\n';
          break;
        case 'r':
          out[w++] = '\r';
          break;
        case 't':
          out[w++] = '\t';
          break;
        case 'u':
          if (!DecodeUnicodeEscape(p, stop, out, out_cap, w)) return false;
          break;
        default:
          return false;
      }
      ++p;
    }
    else
    {
      if (static_cast<unsigned char>(*p) < 0x20U) return false;
      out[w++] = *p++;
    }
  }
  out[w] = '\0';
  return true;
}

}  // namespace json

/// @brief 控制台输入协议模式 / Console command protocol mode.
enum class ConsoleProtocolMode : uint8_t
{
  HUMAN_CLI = 0,
  JSON_LINE = 1,
};

/// @brief 遥测流输出模式 / Periodic telemetry stream output mode.
enum class StreamMode : uint8_t
{
  OFF = 0,
  HUMAN = 1,
  JSON = 2,
};

/// @brief 解析后的控制台命令类型 / Parsed console command kind.
enum class ParsedCmdKind : uint8_t
{
  EMPTY = 0,
  INVALID = 1,
  HELP = 2,
  STATUS = 3,
  OUTPUT_SET = 4,
  CLEAR_FAULT = 5,
  CAL_SHOW = 6,
  CAL_SET = 7,
  CFG_SHOW = 8,
  CFG_SET = 9,
  RESET_ENERGY = 10,
  STREAM_SET = 11,
  BENCH_SET = 12,
  WIFI_SET = 13,
  WIFI_STATUS = 14,
  PAIR_SET = 15,
  BENCH_STATUS = 16,
  BENCH_PREV = 17,
  BENCH_NEXT = 18,
  BENCH_LCD = 19,
  BENCH_BEEP = 20,
  DIAGNOSTICS,
  DISPLAY,
  MONITOR,
  MONITOR_HISTORY,
};

/// @brief 解析后的控制台命令结构（零堆、宿主可测） / Parsed command payload (zero heap).
struct ParsedCommand
{
  ConsoleProtocolMode protocol = ConsoleProtocolMode::HUMAN_CLI;
  ParsedCmdKind kind = ParsedCmdKind::EMPTY;
  uint32_t protocol_version = APP_PROTOCOL_VERSION;
  uint32_t request_id = 0U;

  bool output_enabled = false;
  bool has_output_enabled = false;

  bool has_shunt_gain = false;
  float shunt_gain = 1.0f;
  bool has_voltage_gain = false;
  float voltage_gain = 1.0f;
  bool has_current_offset = false;
  float current_offset_a = 0.0f;
  bool has_voltage_offset = false;
  float voltage_offset_v = 0.0f;

  bool has_ovp = false;
  float ovp_v = 0.0f;
  bool has_uvp = false;
  float uvp_v = 0.0f;
  bool has_uvp_enabled = false;
  bool uvp_enabled = false;
  bool has_ocp = false;
  float ocp_a = 0.0f;
  bool has_otp = false;
  float otp_c = 0.0f;
  bool has_lease_ms = false;
  uint32_t lease_ms = 0U;
  bool has_buzzer_muted = false;
  bool buzzer_muted = false;
  bool has_allow_remote_enable = false;
  bool allow_remote_enable = true;
  bool has_allow_remote_fault_clear = false;
  bool allow_remote_fault_clear = false;
  bool has_espnow_channel = false;
  uint8_t espnow_channel = 1U;

  StreamMode stream_mode = StreamMode::OFF;
  uint32_t stream_interval_ms = 200U;

  bool bench_toggle = false;
  bool bench_enable = false;

  char action[16] = {};
  bool has_rotation = false;
  DisplayRotation rotation = DisplayRotation::DEG_90;
  bool has_ap_ssid = false;
  bool has_ap_pass = false;
  bool has_sta_ssid = false;
  bool has_sta_pass = false;
  char ap_ssid[33] = {};
  char ap_pass[65] = {};
  char sta_ssid[33] = {};
  char sta_pass[65] = {};
  bool has_wifi_enable = false;
  bool has_wifi_mode = false;
  bool wifi_enable = false;
  WifiMode wifi_mode = WifiMode::AP;

  bool pair_enable = false;
  bool clear_peer = false;

  char error_msg[64] = "";
};

// The transport decides when to enqueue the radio change (after sending HTTP).
struct WifiRequest
{
  bool pending = false;
  bool enable = false;
  WifiMode mode = WifiMode::OFF;
};

size_t FormatMonitorHistory(const IAppFacade& facade, const char* line, size_t len,
                            uint32_t id, char* out, size_t cap) noexcept;
bool ParseMonitor(const char* body, size_t len, ControlCommand& cmd) noexcept;
void ParseCalibration(const char* body, size_t len, ParsedCommand& cmd) noexcept;
CommandResult ApplyCalibration(const ParsedCommand& cmd, IAppFacade& facade,
                               CommandSource source) noexcept;
void ParseConfigJson(const char* line, size_t len, bool wifi_only,
                     ParsedCommand& cmd) noexcept;
void ParsePairJson(const char* line, size_t len, ParsedCommand& cmd) noexcept;
CommandResult ApplyConfig(const ParsedCommand& cmd, IAppFacade& facade,
                          CommandSource source, WifiRequest& request) noexcept;

/// @brief 简单令牌桶发送限速器（纯 C++17，零堆） / Simple token-bucket TX rate limiter.
class TxRateLimiter
{
 public:
  explicit constexpr TxRateLimiter(uint32_t bytes_per_sec = 16384U,
                                   uint32_t burst_bytes = 2048U) noexcept
      : bytes_per_sec_(bytes_per_sec), burst_bytes_(burst_bytes), tokens_(burst_bytes)
  {
  }

  /// @brief 尝试消费指定字节发送配额 / Attempt to consume `bytes` from rate budget.
  bool TryConsume(uint32_t now_ms, size_t bytes) noexcept
  {
    if (!initialized_)
    {
      initialized_ = true;
      last_ms_ = now_ms;
      tokens_ = burst_bytes_;
    }
    const uint32_t elapsed_ms = now_ms - last_ms_;
    if (elapsed_ms > 0U)
    {
      const uint64_t refill =
          (static_cast<uint64_t>(elapsed_ms) * static_cast<uint64_t>(bytes_per_sec_)) /
          1000ULL;
      const uint64_t next = static_cast<uint64_t>(tokens_) + refill;
      tokens_ = (next > burst_bytes_) ? burst_bytes_ : static_cast<uint32_t>(next);
      last_ms_ = now_ms;
    }
    if (bytes > tokens_)
    {
      return false;
    }
    tokens_ -= static_cast<uint32_t>(bytes);
    return true;
  }

  void Reset(uint32_t now_ms) noexcept
  {
    initialized_ = true;
    last_ms_ = now_ms;
    tokens_ = burst_bytes_;
  }

 private:
  uint32_t bytes_per_sec_ = 16384U;
  uint32_t burst_bytes_ = 2048U;
  uint32_t tokens_ = 2048U;
  uint32_t last_ms_ = 0U;
  bool initialized_ = false;
};

/// @brief 纯 C++17 控制台命令解析与执行引擎（无 ESP-IDF/LibXR 依赖，支持宿主单元测试）。
///        Pure C++17 console parser and command processor (host-testable, zero heap).
class UsbConsoleProcessor
{
 public:
  static constexpr size_t kMaxLineBytes = 384U;
  static constexpr size_t kMaxResponseBytes = 3072U;
  static constexpr uint32_t kMinStreamIntervalMs = 20U;
  static constexpr uint32_t kMaxStreamIntervalMs = 10000U;

  /// @brief 解析单行 CLI 或 JSON-line 指令 / Parse a single CLI or JSON-line command.
  static ParsedCommand ParseLine(const char* line, size_t len) noexcept;

  /// @brief 执行单行指令并格式化输出到调用方缓冲区 / Execute command and format response.
  size_t ProcessLine(const char* line, size_t len, IAppFacade& facade, char* out_buf,
                     size_t out_cap) noexcept;

  /// @brief 按配置周期生成流式遥测输出 / Generate periodic telemetry line when due.
  size_t PollStream(IAppFacade& facade, char* out_buf, size_t out_cap) noexcept;

  /// @brief 格式化状态 JSON 响应 / Format authoritative status JSON payload.
  static size_t FormatStatusJson(
      const PowerSnapshot& snap, const NetStatus& net, uint32_t request_id, char* out_buf,
      size_t out_cap, DisplayRotation rotation = DisplayRotation::DEG_90) noexcept;

  /// @brief 格式化人类可读状态行 / Format human-readable status summary.
  static size_t FormatStatusHuman(const PowerSnapshot& snap, const NetStatus& net,
                                  char* out_buf, size_t out_cap) noexcept;

  StreamMode GetStreamMode() const noexcept { return stream_mode_; }
  uint32_t GetStreamIntervalMs() const noexcept { return stream_interval_ms_; }

 private:
  static ParsedCommand ParseJsonLine(const char* line, size_t len) noexcept;
  static ParsedCommand ParseHumanCli(const char* line, size_t len) noexcept;

  StreamMode stream_mode_ = StreamMode::OFF;
  uint32_t stream_interval_ms_ = 200U;
  uint32_t last_stream_ms_ = 0U;
};

#if POWER_METER_HAS_LIBXR_UART

/// @brief LOW 优先级 USB Serial/JTAG 控制台任务（独占 LibXR::UART）。
///        LOW-priority exclusive owner of LibXR::UART / ESP32CDCJtag.
class UsbConsole
{
 public:
  UsbConsole(LibXR::UART& uart, IAppFacade& facade) noexcept;

  UsbConsole(const UsbConsole&) = delete;
  UsbConsole& operator=(const UsbConsole&) = delete;

  /// @brief 启动控制台任务（默认 LOW 优先级、4096 B 栈） / Start console task.
  void Start(uint32_t stack_bytes = 4096U,
             LibXR::Thread::Priority priority = LibXR::Thread::Priority::LOW);

  /// @brief 停止控制台并释放串口（刷写前调用） / Pause/release console I/O for flashing.
  void ReleaseForFlash() noexcept;

  /// @brief 恢复控制台运行 / Resume console I/O if previously released.
  void Resume() noexcept;

  bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }

 private:
  static void TaskEntry(UsbConsole* self);
  void RunLoop();
  void FeedBytes(const uint8_t* data, size_t len);
  void WriteLine(const char* data, size_t len, bool stream = false);

  LibXR::UART& uart_;
  IAppFacade& facade_;
  LibXR::Thread thread_{};
  LibXR::Semaphore rx_sem_{0};
  UsbConsoleProcessor processor_{};
  TxRateLimiter rate_limiter_{81920U, 4096U};

  std::atomic<bool> started_{false};
  std::atomic<bool> running_{false};
  std::atomic<bool> released_for_flash_{false};

  char line_buf_[UsbConsoleProcessor::kMaxLineBytes] = {};
  size_t line_len_ = 0U;
  bool line_overflow_ = false;
  char resp_buf_[UsbConsoleProcessor::kMaxResponseBytes] = {};
};

#endif  // POWER_METER_HAS_LIBXR_UART

}  // namespace power_meter::comms
