#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace power_meter
{

/// @brief 应用层协议版本号 / Application protocol version.
static constexpr uint32_t APP_PROTOCOL_VERSION = 1U;

/// @brief 持久化配置结构体版本号 / Persistent settings schema version.
static constexpr uint32_t SETTINGS_SCHEMA_VERSION = 1U;

/// @brief 实时波形环形缓冲分桶数量 / Number of downsampled min/max waveform buckets.
static constexpr size_t WAVEFORM_BUCKET_COUNT = 120U;

/// @brief 硬件板型标识 / Target PCB hardware variant.
enum class BoardVariant : uint8_t
{
  UNKNOWN = 0,        ///< 未知板型 / Unknown board variant
  NORMAL_INA226 = 1,  ///< 普通版（INA226，2 mΩ）/ Normal board (INA226, 2 mOhm)
  PRO_INA228 = 2,     ///< Pro 版（INA228，0.5 mΩ）/ Pro board (INA228, 0.5 mOhm)
};

/// @brief 计量传感器类型 / Power monitor sensor type.
enum class SensorType : uint8_t
{
  NONE = 0,    ///< 未绑定传感器 / No sensor
  INA226 = 1,  ///< TI INA226
  INA228 = 2,  ///< TI INA228
};

/// @brief 屏幕旋转方向 / Display orientation.
enum class DisplayRotation : uint8_t
{
  DEG_90 = 0,   ///< 90 度横屏 / 90-degree landscape
  DEG_270 = 1,  ///< 270 度反向横屏 / 270-degree inverted landscape
};

/// @brief Wi-Fi 工作模式 / Wi-Fi operating mode.
enum class WifiMode : uint8_t
{
  OFF = 0,  ///< 离线关闭 / Offline (disabled)
  AP = 1,   ///< 热点模式 / SoftAP mode
  STA = 2,  ///< 客户端模式 / Station mode
};

/// @brief 遥控器硬件形态 / Paired remote controller variant.
enum class RemoteMode : uint8_t
{
  NONE = 0,             ///< 未连接/未知 / None or unknown
  PORTABLE_BUTTON = 1,  ///< 便携按键版 / Portable wake-on-press button remote
  ALWAYS_ON_ESTOP = 2,  ///< 常在线急停版 / Always-on heartbeat E-stop remote
};

/// @brief 功率输出安全状态机状态 / Safety state machine states for load output control.
enum class PowerState : uint8_t
{
  BOOT_SELF_TEST = 0,  ///< 启动自检中（输出强制关断）/ Boot self-test (output OFF)
  OFF = 1,             ///< 安全关断状态 / Load output OFF
  ON = 2,              ///< 输出开通状态 / Load output ON
  FAULT_LATCHED = 3,   ///< 保护故障锁存状态 / Protection fault latched (output OFF)
};

/// @brief 保护与运行故障码 / Protection and runtime fault codes.
enum class FaultCode : uint8_t
{
  NONE = 0,                  ///< 无故障 / No fault
  OVER_CURRENT = 1,          ///< 过流保护（OCP）/ Over-current protection
  OVER_VOLTAGE = 2,          ///< 过压保护（OVP）/ Over-voltage protection
  UNDER_VOLTAGE = 3,         ///< 欠压保护（UVP）/ Under-voltage protection
  OVER_TEMP_DIE = 4,         ///< 芯片结温超温（OTP Die）/ Die over-temperature
  OVER_TEMP_EXT = 5,         ///< 外部温度超温（OTP Ext）/ External over-temperature
  SENSOR_OFFLINE = 6,        ///< 传感器离线或总线异常 / Sensor offline or bus fault
  SENSOR_STALE = 7,          ///< 有效样本超时过期 / Valid sensor samples stale
  REMOTE_LEASE_TIMEOUT = 8,  ///< 常在线遥控租约超时 / Always-on remote lease timeout
  REMOTE_ESTOP = 9,          ///< 遥控器急停触发 / Remote emergency stop triggered
  SELF_TEST_FAILED = 10,     ///< 上电自检失败 / Boot self-test failed
  SENSOR_OVERFLOW = 11,      ///< 计量溢出 / Measurement overflow
  SENSOR_MEMORY = 12,        ///< 传感器校验错误 / Sensor trim checksum failure
  SENSOR_ID = 13,            ///< 传感器型号错误 / Sensor identity mismatch
};

/// @brief 控制指令与事件来源 / Origin of a control command or system event.
enum class CommandSource : uint8_t
{
  NONE = 0,           ///< 未知来源 / Unknown source
  LOCAL_BUTTON = 1,   ///< 本机物理按键 / Local physical button
  LOCAL_UI = 2,       ///< 本机菜单界面 / Local UI action
  USB_CONSOLE = 3,    ///< USB 串口命令行/JSON / USB CDC console or JSON protocol
  HTTP_API = 4,       ///< 网页 REST API v1 / Web HTTP REST API v1
  ESPNOW_REMOTE = 5,  ///< ESP-NOW 无线遥控器 / ESP-NOW wireless remote
  PROTECTION = 6,     ///< 保护逻辑内部触发 / Internal protection trip
  SYSTEM = 7,         ///< 系统启动或看门狗 / System initialization or supervisor
};

/// @brief 发往 PowerControl 的控制指令类型 / Control command types for PowerControl.
enum class CommandType : uint8_t
{
  NONE = 0,                 ///< 空指令 / No-op
  SET_OUTPUT = 1,           ///< 请求开通或关断（enabled=true/false）/ Request ON or OFF
  EMERGENCY_OFF = 2,        ///< 无条件立即急停关断 / Unconditional immediate OFF
  CLEAR_FAULT = 3,          ///< 请求解除故障锁存 / Request fault latch clear
  MUTE_BUZZER = 4,          ///< 静音或取消静音蜂鸣器 / Mute or unmute buzzer
  REMOTE_HEARTBEAT = 5,     ///< 续期遥控租约（永不开通）/ Renew lease (never enables)
  REMOTE_LEASE_CONFIG = 6,  ///< 配置遥控租约监控开关与超时 / Configure lease monitoring
  UPDATE_PROTECTION = 7,    ///< 更新保护阈值配置 / Update protection limits
  RESET_ENERGY = 8,         ///< 清零电量与峰值统计 / Reset energy and peak statistics
  UPDATE_CALIBRATION = 9,   ///< 更新传感器运行时校准 / Update runtime calibration
  APPLY_SETTINGS = 10,  ///< 整组控制策略 / Apply the complete control policy in one step.
  MONITOR_START = 11,
  MONITOR_STOP = 12,
  MONITOR_RESET = 13,
};

/// @brief 控制指令执行结果 / Authoritative command execution result.
enum class CommandResult : uint8_t
{
  OK = 0,                      ///< 执行成功 / Command accepted and applied
  REJECTED_FAULT_LATCHED = 1,  ///< 处于故障锁存状态 / Rejected: fault latched (409)
  REJECTED_FAULT_ACTIVE = 2,   ///< 故障条件尚未消除 / Rejected: condition active (409)
  REJECTED_LOCAL_CONFIRM_REQ =
      3,                      ///< 需要本机确认 / Rejected: local confirm required (403)
  REJECTED_STALE_EPOCH = 4,   ///< 开通代次已过期 / Rejected: stale enable_epoch (409)
  REJECTED_RATE_LIMITED = 5,  ///< 开通请求限频 / Rejected: enable rate-limited (503)
  REJECTED_NOT_READY = 6,     ///< 系统未就绪或自检中 / Rejected: not ready (503)
  REJECTED_INVALID_ARG = 7,   ///< 参数非法 / Rejected: invalid argument (400)
  REJECTED_FORBIDDEN = 8,     ///< 策略禁止该入口 / Rejected: forbidden by policy (403)
  REJECTED_QUEUE_FULL = 9,    ///< 指令队列满 / Rejected: command queue full (503)
  REJECTED_TIMEOUT = 10,      ///< 等待执行超时 / Rejected: execution timeout (503)
  REJECTED_STORAGE_ERR = 11,  ///< 持久化存储失败 / Rejected: storage error (503)
};

/// @brief 发往 UIManager 的界面事件类型 / UI event kinds sent to UIManager.
enum class UiEventType : uint8_t
{
  NONE = 0,
  PAGE_PREV = 1,
  PAGE_NEXT = 2,
  ROTATE_TOGGLE = 3,
  SKIP_SPLASH = 4,
  FAULT_OR_ESTOP_INTERRUPT = 5,
  LOCAL_CONFIRM = 6,
  TOGGLE_MUTE = 7,
  TOGGLE_WIFI = 8,
  TOGGLE_DIAGNOSTIC = 9,
  ENTER_DIAGNOSTIC = 10,
  EXIT_DIAGNOSTIC = 11,
  START_PAIRING = 12,
  RESET_ENERGY = 13,
  REINIT_DISPLAY = 14,
};

/// @brief 发往 InputBuzzer 的蜂鸣器提示音事件类型 / Non-blocking buzzer pattern events.
enum class AlarmEventType : uint8_t
{
  NONE = 0,
  KEY_CLICK = 1,
  OUTPUT_ON = 2,
  OUTPUT_OFF = 3,
  EMERGENCY_OFF = 4,
  FAULT_ALARM = 5,
  FAULT_CLEARED = 6,
  REJECTED = 7,
  BOOT_OK = 8,
  PAIR_OK = 9,
};

constexpr const char* ToString(BoardVariant v)
{
  switch (v)
  {
    case BoardVariant::NORMAL_INA226:
      return "normal";
    case BoardVariant::PRO_INA228:
      return "pro";
    default:
      return "unknown";
  }
}

constexpr const char* ToString(SensorType t)
{
  switch (t)
  {
    case SensorType::INA226:
      return "INA226";
    case SensorType::INA228:
      return "INA228";
    default:
      return "NONE";
  }
}

constexpr const char* ToString(PowerState s)
{
  switch (s)
  {
    case PowerState::BOOT_SELF_TEST:
      return "BOOT_SELF_TEST";
    case PowerState::OFF:
      return "OFF";
    case PowerState::ON:
      return "ON";
    case PowerState::FAULT_LATCHED:
      return "FAULT_LATCHED";
    default:
      return "UNKNOWN";
  }
}

constexpr const char* ToString(FaultCode f)
{
  switch (f)
  {
    case FaultCode::NONE:
      return "NONE";
    case FaultCode::OVER_CURRENT:
      return "OVER_CURRENT";
    case FaultCode::OVER_VOLTAGE:
      return "OVER_VOLTAGE";
    case FaultCode::UNDER_VOLTAGE:
      return "UNDER_VOLTAGE";
    case FaultCode::OVER_TEMP_DIE:
      return "OVER_TEMP_DIE";
    case FaultCode::OVER_TEMP_EXT:
      return "OVER_TEMP_EXT";
    case FaultCode::SENSOR_OFFLINE:
      return "SENSOR_OFFLINE";
    case FaultCode::SENSOR_STALE:
      return "SENSOR_STALE";
    case FaultCode::REMOTE_LEASE_TIMEOUT:
      return "REMOTE_LEASE_TIMEOUT";
    case FaultCode::REMOTE_ESTOP:
      return "REMOTE_ESTOP";
    case FaultCode::SELF_TEST_FAILED:
      return "SELF_TEST_FAILED";
    case FaultCode::SENSOR_OVERFLOW:
      return "SENSOR_OVERFLOW";
    case FaultCode::SENSOR_MEMORY:
      return "SENSOR_MEMORY";
    case FaultCode::SENSOR_ID:
      return "SENSOR_ID";
    default:
      return "UNKNOWN";
  }
}

constexpr const char* ToString(CommandSource src)
{
  switch (src)
  {
    case CommandSource::LOCAL_BUTTON:
      return "local_button";
    case CommandSource::LOCAL_UI:
      return "local_ui";
    case CommandSource::USB_CONSOLE:
      return "usb_console";
    case CommandSource::HTTP_API:
      return "http_api";
    case CommandSource::ESPNOW_REMOTE:
      return "espnow_remote";
    case CommandSource::PROTECTION:
      return "protection";
    case CommandSource::SYSTEM:
      return "system";
    default:
      return "none";
  }
}

constexpr const char* ToString(CommandResult res)
{
  switch (res)
  {
    case CommandResult::OK:
      return "OK";
    case CommandResult::REJECTED_FAULT_LATCHED:
      return "FAULT_LATCHED";
    case CommandResult::REJECTED_FAULT_ACTIVE:
      return "FAULT_ACTIVE";
    case CommandResult::REJECTED_LOCAL_CONFIRM_REQ:
      return "LOCAL_CONFIRM_REQUIRED";
    case CommandResult::REJECTED_STALE_EPOCH:
      return "STALE_EPOCH";
    case CommandResult::REJECTED_RATE_LIMITED:
      return "RATE_LIMITED";
    case CommandResult::REJECTED_NOT_READY:
      return "NOT_READY";
    case CommandResult::REJECTED_INVALID_ARG:
      return "INVALID_ARG";
    case CommandResult::REJECTED_FORBIDDEN:
      return "FORBIDDEN";
    case CommandResult::REJECTED_QUEUE_FULL:
      return "QUEUE_FULL";
    case CommandResult::REJECTED_TIMEOUT:
      return "TIMEOUT";
    case CommandResult::REJECTED_STORAGE_ERR:
      return "STORAGE_ERR";
    default:
      return "UNKNOWN";
  }
}

constexpr const char* ToString(WifiMode mode)
{
  switch (mode)
  {
    case WifiMode::AP:
      return "ap";
    case WifiMode::STA:
      return "sta";
    default:
      return "off";
  }
}

constexpr const char* ToString(RemoteMode mode)
{
  switch (mode)
  {
    case RemoteMode::PORTABLE_BUTTON:
      return "portable";
    case RemoteMode::ALWAYS_ON_ESTOP:
      return "estop";
    default:
      return "none";
  }
}

/// @brief 传感器运行时校准参数 / Runtime sensor calibration parameters.
struct CalibrationData
{
  float shunt_gain = 1.0f;        ///< 分流/电流微调增益（必须有限且 > 0）
  float current_offset_a = 0.0f;  ///< 零点电流偏置 (A)
  float voltage_gain = 1.0f;      ///< 总线电压微调增益（必须有限且 > 0）
  float voltage_offset_v = 0.0f;  ///< 总线电压偏置 (V)

  static bool IsValid(const CalibrationData& cal)
  {
    if (!std::isfinite(cal.shunt_gain) || !std::isfinite(cal.current_offset_a) ||
        !std::isfinite(cal.voltage_gain) || !std::isfinite(cal.voltage_offset_v))
    {
      return false;
    }
    if (cal.shunt_gain <= 0.1f || cal.shunt_gain >= 10.0f)
    {
      return false;
    }
    if (cal.voltage_gain <= 0.1f || cal.voltage_gain >= 10.0f)
    {
      return false;
    }
    if (std::fabs(cal.current_offset_a) > 50.0f ||
        std::fabs(cal.voltage_offset_v) > 20.0f)
    {
      return false;
    }
    return true;
  }
};

/// @brief 安全保护阈值配置 / Protection threshold configuration.
struct ProtectionConfig
{
  float ocp_limit_a = 20.0f;                ///< 过流阈值 (A, 按绝对值比较)
  float ovp_limit_v = 30.0f;                ///< 过压阈值 (V)
  float uvp_limit_v = 0.0f;                 ///< 欠压阈值 (V, uvp_enabled=true 且 >0 生效)
  float otp_die_limit_c = 85.0f;            ///< 芯片结温超温阈值 (°C)
  float otp_ext_limit_c = 80.0f;            ///< 外部温度传感器超温阈值 (°C)
  uint32_t sensor_stale_timeout_ms = 250U;  ///< 样本过期超时 (ms)
  uint32_t remote_lease_timeout_ms = 1500U;  ///< 常在线遥控租约超时 (ms)
  uint32_t enable_min_interval_ms = 300U;    ///< 开通限频间隔 (ms, 仅限开通，不限关断)
  uint16_t ocp_debounce_ms = 0U;             ///< 过流去抖时间 (ms, 0 表示即时触发)
  uint16_t ovp_debounce_ms = 0U;             ///< 过压去抖时间 (ms)
  uint16_t uvp_debounce_ms = 50U;            ///< 欠压去抖时间 (ms)
  bool uvp_enabled = false;                  ///< 是否启用欠压保护

  static bool IsValid(const ProtectionConfig& cfg)
  {
    if (!std::isfinite(cfg.ocp_limit_a) || !std::isfinite(cfg.ovp_limit_v) ||
        !std::isfinite(cfg.uvp_limit_v) || !std::isfinite(cfg.otp_die_limit_c) ||
        !std::isfinite(cfg.otp_ext_limit_c))
    {
      return false;
    }
    if (cfg.ocp_limit_a <= 0.0f || cfg.ocp_limit_a > 500.0f)
    {
      return false;
    }
    if (cfg.ovp_limit_v <= 0.0f || cfg.ovp_limit_v > 100.0f)
    {
      return false;
    }
    if (cfg.uvp_limit_v < 0.0f || cfg.uvp_limit_v >= cfg.ovp_limit_v)
    {
      return false;
    }
    if (cfg.otp_die_limit_c <= 0.0f || cfg.otp_die_limit_c > 150.0f)
    {
      return false;
    }
    if (cfg.otp_ext_limit_c <= 0.0f || cfg.otp_ext_limit_c > 150.0f)
    {
      return false;
    }
    if (cfg.sensor_stale_timeout_ms < 50U || cfg.sensor_stale_timeout_ms > 10000U)
    {
      return false;
    }
    if (cfg.remote_lease_timeout_ms < 200U || cfg.remote_lease_timeout_ms > 60000U)
    {
      return false;
    }
    if (cfg.enable_min_interval_ms > 5000U)
    {
      return false;
    }
    return true;
  }
};

/// @brief 持久化系统设置（绝不持久化输出开通状态）
///        Persistent system settings (never persists load output ON state).
struct SettingsData
{
  uint32_t schema_version = SETTINGS_SCHEMA_VERSION;
  BoardVariant board_variant = BoardVariant::NORMAL_INA226;
  DisplayRotation rotation = DisplayRotation::DEG_90;
  WifiMode wifi_mode = WifiMode::AP;  ///< Last selected AP/STA, even while disabled.
  uint8_t espnow_channel = 1U;
  bool buzzer_muted = false;
  bool wifi_enabled = false;
  bool allow_remote_enable = true;
  bool allow_remote_fault_clear = false;
  bool remote_estop_lease_required = false;
  bool espnow_paired = false;
  uint8_t espnow_peer_mac[6] = {};
  uint8_t espnow_lmk[16] = {};
  ProtectionConfig protection{};
  CalibrationData calibration{};
  char wifi_ap_ssid[33] = "PowerMeter";
  char wifi_ap_pass[65] = "12345678";
  char wifi_sta_ssid[33] = "";
  char wifi_sta_pass[65] = "";

  WifiMode ActiveWifiMode() const noexcept
  {
    return wifi_enabled ? wifi_mode : WifiMode::OFF;
  }

  void SetWifi(bool enabled, WifiMode mode) noexcept
  {
    if (mode != WifiMode::OFF) wifi_mode = mode;
    wifi_enabled = enabled;
  }

  static bool IsNullTerminated(const char* str, size_t max_len)
  {
    for (size_t i = 0; i < max_len; ++i)
    {
      if (str[i] == '\0')
      {
        return true;
      }
    }
    return false;
  }

  static bool IsValid(const SettingsData& s, BoardVariant expected_board)
  {
    if (s.schema_version != SETTINGS_SCHEMA_VERSION)
    {
      return false;
    }
    if (s.board_variant != expected_board || expected_board == BoardVariant::UNKNOWN)
    {
      return false;
    }
    if (static_cast<uint8_t>(s.rotation) > static_cast<uint8_t>(DisplayRotation::DEG_270))
    {
      return false;
    }
    if (static_cast<uint8_t>(s.wifi_mode) > static_cast<uint8_t>(WifiMode::STA))
    {
      return false;
    }
    if (s.espnow_channel < 1U || s.espnow_channel > 14U)
    {
      return false;
    }
    if (!ProtectionConfig::IsValid(s.protection) ||
        !CalibrationData::IsValid(s.calibration))
    {
      return false;
    }
    if (!IsNullTerminated(s.wifi_ap_ssid, sizeof(s.wifi_ap_ssid)) ||
        !IsNullTerminated(s.wifi_ap_pass, sizeof(s.wifi_ap_pass)) ||
        !IsNullTerminated(s.wifi_sta_ssid, sizeof(s.wifi_sta_ssid)) ||
        !IsNullTerminated(s.wifi_sta_pass, sizeof(s.wifi_sta_pass)))
    {
      return false;
    }
    return true;
  }
};

/// @brief 按板型生成安全默认配置 / Create safe default settings for a board variant.
inline SettingsData MakeDefaultSettings(BoardVariant variant)
{
  SettingsData s{};
  s.schema_version = SETTINGS_SCHEMA_VERSION;
  s.board_variant = (variant == BoardVariant::PRO_INA228) ? BoardVariant::PRO_INA228
                                                          : BoardVariant::NORMAL_INA226;
  s.rotation = DisplayRotation::DEG_90;
  s.wifi_mode = WifiMode::AP;
  s.espnow_channel = 1U;
  s.buzzer_muted = false;
  s.wifi_enabled = false;
  s.allow_remote_enable = true;
  s.allow_remote_fault_clear = false;
  s.remote_estop_lease_required = false;
  s.espnow_paired = false;
  if (s.board_variant == BoardVariant::PRO_INA228)
  {
    s.protection.ocp_limit_a = 40.0f;
    s.protection.ovp_limit_v = 60.0f;
  }
  else
  {
    s.protection.ocp_limit_a = 20.0f;
    s.protection.ovp_limit_v = 30.0f;
  }
  s.protection.uvp_limit_v = 0.0f;
  s.protection.uvp_enabled = false;
  s.protection.otp_die_limit_c = 85.0f;
  s.protection.otp_ext_limit_c = 80.0f;
  s.protection.sensor_stale_timeout_ms = 250U;
  s.protection.remote_lease_timeout_ms = 1500U;
  s.protection.enable_min_interval_ms = 300U;
  s.calibration = CalibrationData{};
  return s;
}

/// @brief 统一计量样本 / Unified calibrated meter sample.
struct MeterSample
{
  uint32_t seq = 0U;           ///< 单调递增有效采样序号 / Monotonic valid sample sequence
  uint32_t timestamp_ms = 0U;  ///< 采样完成毫秒时间戳 / Sample timestamp (ms)
  float bus_voltage_v = 0.0f;  ///< 校准后总线电压 (V)
  float shunt_voltage_v = 0.0f;          ///< 原始分流电压 (V)
  float current_a = 0.0f;                ///< 校准后有符号电流 (A)
  float power_w = 0.0f;                  ///< 有符号功率 (W) = bus_voltage_v * current_a
  float die_temp_c = 0.0f;               ///< 芯片结温 (°C, 仅 has_die_temp=true 有效)
  float ext_temp_c = 0.0f;               ///< 外部温度 (°C, 仅 has_ext_temp=true 有效)
  bool has_die_temp = false;             ///< 是否具备芯片结温数据
  bool has_ext_temp = false;             ///< 是否具备外部温度数据
  bool valid = false;                    ///< 本次采样是否有效
  SensorType source = SensorType::NONE;  ///< 传感器来源
  FaultCode sensor_fault = FaultCode::NONE;  ///< 无效样本的原因 / Invalid sample cause
};

/// @brief 电量累计、峰值与采样率统计 / Double-precision energy, peak, and rate
/// statistics.
struct EnergyStats
{
  double mah = 0.0;                  ///< 累计电荷量 (mAh, 双精度梯形积分)
  double mwh = 0.0;                  ///< 累计电能 (mWh, 双精度梯形积分)
  float peak_voltage_v = 0.0f;       ///< 峰值电压 (V)
  float peak_current_a = 0.0f;       ///< 峰值电流绝对值 (A)
  float peak_power_w = 0.0f;         ///< 峰值功率绝对值 (W)
  uint32_t active_runtime_ms = 0U;   ///< 有效运行累计时长 (ms)
  uint32_t valid_samples = 0U;       ///< 累计有效样本数
  float effective_sample_hz = 0.0f;  ///< 有效采样更新率 (Hz)
  float poll_hz = 0.0f;              ///< 传感器轮询速率 (Hz)
};

/// @brief 波形降采样极值桶 / Min/max downsampled waveform bucket.
struct WaveformBucket
{
  float min_current_a = 0.0f;
  float max_current_a = 0.0f;
  float min_voltage_v = 0.0f;
  float max_voltage_v = 0.0f;
  float min_power_w = 0.0f;
  float max_power_w = 0.0f;
  uint32_t timestamp_ms = 0U;
  uint16_t sample_count = 0U;
  bool valid = false;
};

/// @brief 实时波形完整快照 / Snapshot of downsampled waveform buckets (oldest to newest).
struct WaveformSnapshot
{
  WaveformBucket buckets[WAVEFORM_BUCKET_COUNT] = {};
  uint16_t count = 0U;
  uint32_t bucket_span_ms = 100U;
  uint32_t seq = 0U;
};

/// @brief 故障锁存详细记录 / Detailed fault latch record.
struct FaultRecord
{
  FaultCode code = FaultCode::NONE;
  uint32_t timestamp_ms = 0U;
  float trigger_value = 0.0f;
  float threshold_value = 0.0f;
  bool condition_cleared = true;
  bool local_confirmed = false;
};

/// @brief ESP-NOW 遥控器连接与租约状态 / ESP-NOW remote status and lease telemetry.
struct RemoteStatus
{
  bool paired = false;
  bool pairing_active = false;
  bool lease_active = false;
  bool link_alive = false;
  RemoteMode mode = RemoteMode::NONE;
  uint8_t peer_mac[6] = {};
  uint32_t session_id = 0U;
  uint32_t last_seq = 0U;
  uint32_t last_rx_ms = 0U;
  uint32_t lease_remaining_ms = 0U;
  int8_t last_rssi = 0;
};

/// @brief Wi-Fi 与网络服务状态 / Wi-Fi, HTTP, and ESP-NOW network status.
struct NetStatus
{
  bool wifi_enabled = false;
  WifiMode mode = WifiMode::OFF;
  bool connected = false;
  bool ap_running = false;
  bool http_running = false;
  bool espnow_ready = false;
  uint8_t sta_clients = 0U;
  uint8_t channel = 1U;
  int8_t rssi = 0;
  char ssid[33] = "";
  char ip[16] = "0.0.0.0";
  char mac[18] = "00:00:00:00:00:00";
  RemoteStatus remote{};
};

// Negative limits disable just that channel. The control task owns the session.
struct MonitorLimits
{
  float power = -1.f;
  float voltage = -1.f;
  float current = -1.f;
};

// Only completed intervals enter the ring. Publish the open interval in status.
static constexpr size_t MONITOR_HISTORY_SIZE = 64U;
static constexpr uint32_t MONITOR_CAPACITY = 79U * 170U;
enum class MonitorInput : uint8_t
{
  POWER,
  VOLTAGE,
  CURRENT
};
struct MonitorEvent
{
  uint32_t session = 0;
  uint32_t number = 0;
  uint32_t start_ms = 0;
  uint32_t duration_ms = 0;
  float peak = 0.f;
  uint32_t points = 0;
  uint32_t end_ms = 0;
};

struct MonitorChannel
{
  float peak = 0.f;
  uint32_t count = 0;
  uint32_t over_samples = 0;
  uint32_t over_ms = 0;
  bool above = false;
  MonitorEvent active{};

  void Advance(uint32_t dt)
  {
    if (!above) return;
    over_ms += dt;
    active.duration_ms += dt;
  }
};

struct MonitorSession
{
  bool running = false;
  bool full = false;
  bool interrupted = false;
  bool storage_error = false;
  uint32_t session = 0;  // Session token, independent of the device uptime.
  uint32_t origin_ms = 0;
  uint32_t samples = 0;
  MonitorLimits limits{};
  MonitorChannel power{}, voltage{}, current{};

  const MonitorChannel& Channel(MonitorInput input) const
  {
    return input == MonitorInput::POWER     ? power
           : input == MonitorInput::VOLTAGE ? voltage
                                            : current;
  }
};

/// @brief 功率计全局权威状态快照（由 PowerControl 单一生产）
///        Authoritative power meter snapshot published solely by PowerControl.
struct PowerSnapshot
{
  uint32_t snapshot_seq = 0U;
  uint32_t now_ms = 0U;
  BoardVariant board_variant = BoardVariant::NORMAL_INA226;
  PowerState state = PowerState::BOOT_SELF_TEST;
  bool output_enabled = false;
  uint32_t enable_epoch = 0U;
  CommandSource last_control_source = CommandSource::SYSTEM;
  uint32_t last_transition_ms = 0U;
  uint32_t on_duration_ms = 0U;
  uint32_t sample_age_ms = 0U;
  bool sensor_online = false;
  bool buzzer_muted = false;
  bool remote_lease_active = false;
  uint32_t remote_lease_remaining_ms = 0U;
  FaultRecord fault{};
  MeterSample sample{};
  EnergyStats energy{};
  MonitorSession monitor{};
};

/// @brief 控制指令消息 / Control command message.
struct ControlCommand
{
  CommandType type = CommandType::NONE;
  CommandSource source = CommandSource::NONE;
  uint32_t request_id = 0U;
  MonitorLimits limits{};
  uint32_t expected_epoch = 0U;
  uint32_t timestamp_ms = 0U;
  bool enabled = false;
  bool local_confirmed = false;
  uint32_t param_u32 = 0U;
  bool require_lease = false;
  bool reset_peer = false;
  bool allow_remote_enable = false;
  bool allow_remote_fault_clear = false;
  ProtectionConfig protection{};
  CalibrationData calibration{};
};

/// @brief 一次提交整组控制策略 / Apply protection, permissions, mute and lease together.
inline ControlCommand MakeSettingsCommand(const SettingsData& s, CommandSource source,
                                          bool reset_peer)
{
  ControlCommand cmd{};
  cmd.type = CommandType::APPLY_SETTINGS;
  cmd.source = source;
  cmd.protection = s.protection;
  cmd.enabled = s.buzzer_muted;
  cmd.require_lease = s.remote_estop_lease_required;
  cmd.reset_peer = reset_peer;
  cmd.allow_remote_enable = s.allow_remote_enable;
  cmd.allow_remote_fault_clear = s.allow_remote_fault_clear;
  return cmd;
}

/// @brief UI 事件消息 / UI event message.
struct UiEvent
{
  UiEventType type = UiEventType::NONE;
  CommandSource source = CommandSource::NONE;
  uint32_t timestamp_ms = 0U;
  uint32_t param = 0U;
};

/// @brief 蜂鸣器报警音事件消息 / Buzzer alarm pattern event message.
struct AlarmEvent
{
  AlarmEventType type = AlarmEventType::NONE;
  uint32_t timestamp_ms = 0U;
};

static_assert(std::is_trivially_copyable_v<CalibrationData>);
static_assert(std::is_trivially_copyable_v<ProtectionConfig>);
static_assert(std::is_trivially_copyable_v<SettingsData>);
static_assert(std::is_trivially_copyable_v<MeterSample>);
static_assert(std::is_trivially_copyable_v<EnergyStats>);
static_assert(std::is_trivially_copyable_v<WaveformBucket>);
static_assert(std::is_trivially_copyable_v<WaveformSnapshot>);
static_assert(std::is_trivially_copyable_v<FaultRecord>);
static_assert(std::is_trivially_copyable_v<RemoteStatus>);
static_assert(std::is_trivially_copyable_v<NetStatus>);
static_assert(std::is_trivially_copyable_v<PowerSnapshot>);
static_assert(std::is_trivially_copyable_v<ControlCommand>);
static_assert(std::is_trivially_copyable_v<UiEvent>);
static_assert(std::is_trivially_copyable_v<AlarmEvent>);

/**
 * @brief 单写多读双缓冲快照。读者可在写者被抢占时读取上次完整发布的值。
 *        One serialized writer, multiple readers. Publish only after the inactive
 *        bank is complete. A preempted writer never prevents a reader from finishing.
 *        Atomic words protect slow readers if the writer laps them and reuses a bank.
 */
template <typename T>
class LatestSnapshot
{
  static_assert(std::is_trivially_copyable_v<T>,
                "LatestSnapshot requires a trivially copyable type");
  static_assert(std::is_default_constructible_v<T>,
                "LatestSnapshot requires a default-constructible type");

 public:
  struct ZeroInitTag
  {
  };

  LatestSnapshot()
  {
    T initial{};
    Store(initial);
  }

  explicit LatestSnapshot(ZeroInitTag) noexcept
  {
    for (size_t i = 0; i < WORD_COUNT; ++i)
    {
      words_[0][i].store(0U, std::memory_order_relaxed);
    }
    seq_.store(0U, std::memory_order_release);
  }

  explicit LatestSnapshot(const T& initial) { Store(initial); }

  /// @brief 单生产者发布完整快照（零大栈拷贝）/ Publish snapshot (zero large stack copy).
  void Store(const T& value) noexcept
  {
    const auto* src = reinterpret_cast<const uint8_t*>(&value);
    const uint32_t SEQ = seq_.load(std::memory_order_relaxed);
    auto& bank = words_[(SEQ + 1U) & 1U];
    std::atomic_thread_fence(std::memory_order_release);

    for (size_t i = 0; i < WORD_COUNT; ++i)
    {
      uint32_t word = 0U;
      const size_t OFFSET = i * sizeof(uint32_t);
      const size_t REMAIN = sizeof(T) - OFFSET;
      const size_t CHUNK = (REMAIN < sizeof(uint32_t)) ? REMAIN : sizeof(uint32_t);
      std::memcpy(&word, src + OFFSET, CHUNK);
      bank[i].store(word, std::memory_order_relaxed);
    }

    seq_.store(SEQ + 1U, std::memory_order_release);
  }

  /// @brief 无锁读取最新完整快照，返回发布版本号（零大栈拷贝）。
  ///        Lock-free read returning version (zero large stack temporary).
  uint32_t Load(T& output) const noexcept
  {
    auto* dst = reinterpret_cast<uint8_t*>(&output);
    while (true)
    {
      const uint32_t S1 = seq_.load(std::memory_order_acquire);
      const auto& bank = words_[S1 & 1U];
      for (size_t i = 0; i < WORD_COUNT; ++i)
      {
        const uint32_t WORD = bank[i].load(std::memory_order_relaxed);
        const size_t OFFSET = i * sizeof(uint32_t);
        const size_t REMAIN = sizeof(T) - OFFSET;
        const size_t CHUNK = (REMAIN < sizeof(uint32_t)) ? REMAIN : sizeof(uint32_t);
        std::memcpy(dst + OFFSET, &WORD, CHUNK);
      }
      std::atomic_thread_fence(std::memory_order_acquire);
      const uint32_t S2 = seq_.load(std::memory_order_relaxed);
      if (S1 == S2)
      {
        return S2;
      }
    }
  }

  /// @brief 仅在有新版本时拷贝快照 / Load latest snapshot and report whether it changed.
  bool LoadLatest(T& output, uint32_t& last_version) const noexcept
  {
    const uint32_t current = seq_.load(std::memory_order_acquire);
    if (current == last_version)
    {
      return false;
    }
    const uint32_t ver = Load(output);
    const bool updated = (ver != last_version);
    last_version = ver;
    return updated;
  }

  /// @brief 便捷按值返回快照 / Convenience value-returning load.
  T Get() const noexcept
  {
    T out{};
    (void)Load(out);
    return out;
  }

  LatestSnapshot(const LatestSnapshot&) = delete;
  LatestSnapshot& operator=(const LatestSnapshot&) = delete;

 private:
  static constexpr size_t WORD_COUNT =
      (sizeof(T) + sizeof(uint32_t) - 1U) / sizeof(uint32_t);
  std::atomic<uint32_t> seq_{0U};
  std::atomic<uint32_t> words_[2][WORD_COUNT]{};
};

/**
 * @brief 零堆定容单生产者单消费者无锁环形队列。
 *        Zero-heap fixed-capacity lock-free SPSC ring queue.
 */
template <typename T, size_t Capacity>
class SpscRing
{
  static_assert(Capacity >= 1U, "SpscRing capacity must be >= 1");
  static_assert(std::is_trivially_copyable_v<T>,
                "SpscRing requires a trivially copyable type");

 public:
  bool Push(const T& item) noexcept
  {
    const size_t head = head_.load(std::memory_order_relaxed);
    const size_t next = Increment(head);
    if (next == tail_.load(std::memory_order_acquire))
    {
      return false;
    }
    buf_[head] = item;
    head_.store(next, std::memory_order_release);
    return true;
  }

  bool Pop(T& out) noexcept
  {
    const size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire))
    {
      return false;
    }
    out = buf_[tail];
    tail_.store(Increment(tail), std::memory_order_release);
    return true;
  }

  void Reset() noexcept
  {
    tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
  }

  bool Empty() const noexcept
  {
    return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
  }

  size_t Size() const noexcept
  {
    const size_t h = head_.load(std::memory_order_acquire);
    const size_t t = tail_.load(std::memory_order_acquire);
    return (h >= t) ? (h - t) : (STORAGE_SIZE - t + h);
  }

 private:
  static constexpr size_t STORAGE_SIZE = Capacity + 1U;
  static constexpr size_t Increment(size_t idx) noexcept
  {
    return (idx + 1U == STORAGE_SIZE) ? 0U : (idx + 1U);
  }

  std::array<T, STORAGE_SIZE> buf_{};
  std::atomic<size_t> head_{0U};
  std::atomic<size_t> tail_{0U};
};

/**
 * @brief 零堆定容多生产者单消费者原子槽池队列（语义对齐 LibXR::SlotPool）。
 *        Zero-heap bounded MPSC/MPMC atomic slot queue (SlotPool semantics, pure C++17).
 */
template <typename T, size_t Capacity>
class AtomicSlotQueue
{
  static_assert(Capacity >= 1U, "AtomicSlotQueue capacity must be >= 1");
  static_assert(std::is_trivially_copyable_v<T>,
                "AtomicSlotQueue requires a trivially copyable type");

 public:
  AtomicSlotQueue()
  {
    for (size_t i = 0; i < Capacity; ++i)
    {
      states_[i].store(SLOT_FREE, std::memory_order_relaxed);
      seqs_[i].store(0U, std::memory_order_relaxed);
    }
  }

  bool Put(const T& item) noexcept
  {
    for (size_t i = 0; i < Capacity; ++i)
    {
      uint32_t expected = SLOT_FREE;
      if (states_[i].compare_exchange_strong(expected, SLOT_WRITING,
                                             std::memory_order_acq_rel,
                                             std::memory_order_relaxed))
      {
        slots_[i] = item;
        const uint32_t seq = publish_seq_.fetch_add(1U, std::memory_order_relaxed);
        seqs_[i].store(seq, std::memory_order_relaxed);
        states_[i].store(SLOT_READY, std::memory_order_release);
        return true;
      }
    }
    return false;
  }

  bool Get(T& out) noexcept
  {
    while (true)
    {
      size_t best_idx = Capacity;
      uint32_t best_seq = 0U;

      for (size_t i = 0; i < Capacity; ++i)
      {
        if (states_[i].load(std::memory_order_acquire) == SLOT_READY)
        {
          const uint32_t seq = seqs_[i].load(std::memory_order_relaxed);
          if (best_idx == Capacity || SeqBefore(seq, best_seq))
          {
            best_idx = i;
            best_seq = seq;
          }
        }
      }

      if (best_idx == Capacity)
      {
        return false;
      }

      uint32_t expected = SLOT_READY;
      if (states_[best_idx].compare_exchange_strong(expected, SLOT_READING,
                                                    std::memory_order_acq_rel,
                                                    std::memory_order_relaxed))
      {
        out = slots_[best_idx];
        states_[best_idx].store(SLOT_FREE, std::memory_order_release);
        return true;
      }
    }
  }

  static constexpr size_t MaxCapacity() noexcept { return Capacity; }

 private:
  static constexpr uint32_t SLOT_FREE = 0U;
  static constexpr uint32_t SLOT_WRITING = 1U;
  static constexpr uint32_t SLOT_READY = 2U;
  static constexpr uint32_t SLOT_READING = 3U;

  static bool SeqBefore(uint32_t a, uint32_t b) noexcept
  {
    return static_cast<int32_t>(a - b) < 0;
  }

  std::array<T, Capacity> slots_{};
  std::array<std::atomic<uint32_t>, Capacity> states_{};
  std::array<std::atomic<uint32_t>, Capacity> seqs_{};
  std::atomic<uint32_t> publish_seq_{0U};
};

struct DisplayStats
{
  bool ready = false;
  uint8_t mode = 0;
  uint8_t page = 0;
  float fps = 0;
  uint32_t frame_ms = 0;
  uint32_t frames = 0;
  uint32_t errors = 0;
  int last_error = 0;
  int failed_y = -1;
  uint32_t reset_reason = 0;
  uint32_t left_clicks = 0;
  uint32_t right_clicks = 0;
  uint32_t ui_stack_free = 0;
  uint32_t input_stack_free = 0;
  uint32_t low_mask = 0;
  uint32_t low_samples[4] = {};
  bool gpio10_command = false;
  int8_t gpio10_level = -1;  // 0/1 = pad input, -1 = unavailable or switching.
};

/**
 * @brief 应用层统一门面接口，供 UI、USB 控制台与网络服务解耦访问核心控制与状态。
 *        Unified application facade interface for UIManager, UsbConsole, and NetService.
 */
class IAppFacade
{
 public:
  virtual ~IAppFacade() = default;

  /// @brief 获取当前单调毫秒时间戳 / Get monotonic timestamp in milliseconds.
  virtual uint32_t NowMs() const = 0;

  /// @brief 无锁读取最新功率计状态快照 / Lock-free read of latest PowerSnapshot.
  virtual PowerSnapshot GetPowerSnapshot() const = 0;
  virtual void CheckpointMonitor() {}
  virtual MonitorEvent GetMonitorEvent(MonitorInput input, uint32_t number) const = 0;

  /// @brief 无锁读取最新极值波形快照到调用方缓冲（避免大结构体占栈）。
  ///        Lock-free copy of latest WaveformSnapshot into caller storage (stack-safe).
  virtual void GetWaveformSnapshot(WaveformSnapshot& out) const = 0;

  /// @brief 读取当前生效的系统设置 / Read current active SettingsData.
  virtual SettingsData GetSettings() const = 0;

  /// @brief 无锁读取最新网络与遥控状态 / Lock-free read of latest NetStatus.
  virtual NetStatus GetNetStatus() const = 0;
  virtual DisplayStats GetDisplayStats() const = 0;

  /// @brief 同步提交控制指令并等待 PowerControl 权威结果 / Submit command synchronously.
  virtual CommandResult SubmitCommand(const ControlCommand& cmd) = 0;

  /// @brief 非阻塞异步提交控制指令（适用于回调与低延迟路径）/ Submit command
  /// non-blocking.
  virtual CommandResult SubmitCommandAsync(const ControlCommand& cmd) = 0;

  /// @brief 立即触发无条件原子急停并唤醒 PowerControl / Unconditional immediate E-stop.
  virtual void RequestEmergencyOff(CommandSource source, uint32_t request_id = 0U) = 0;

  /// @brief 校验、应用并限频持久化设置 / Validate, apply, and persist settings.
  virtual CommandResult UpdateSettings(const SettingsData& settings,
                                       CommandSource source) = 0;

  /// @brief 校验、应用并持久化运行时校准参数 / Validate, apply, and persist calibration.
  virtual CommandResult UpdateCalibration(const CalibrationData& cal,
                                          CommandSource source) = 0;

  /// @brief 清零电量与峰值统计 / Reset energy accumulators and peak metrics.
  virtual CommandResult ResetEnergy(CommandSource source) = 0;

  /// @brief 向 UIManager 投递界面事件 / Enqueue a UI event for UIManager.
  virtual void PostUiEvent(const UiEvent& ev) = 0;

  /// @brief 由 UIManager 拉取下一条界面事件 / Dequeue the next UI event in UIManager.
  virtual bool PollUiEvent(UiEvent& out) = 0;

  /// @brief 向 InputBuzzer 投递非阻塞提示音事件 / Enqueue a buzzer alarm event.
  virtual void PostAlarmEvent(const AlarmEvent& ev) = 0;

  /// @brief 请求启用/关闭 Wi-Fi 服务 / Request enabling or disabling Wi-Fi service.
  virtual CommandResult RequestWifiEnable(bool enable, WifiMode mode,
                                          CommandSource source) = 0;

  CommandResult ToggleLocalWifi()
  {
    auto settings = GetSettings();
    settings.SetWifi(!settings.wifi_enabled, settings.wifi_mode);
    constexpr auto source = CommandSource::LOCAL_UI;
    const auto saved = UpdateSettings(settings, source);
    if (saved != CommandResult::OK && saved != CommandResult::REJECTED_STORAGE_ERR)
      return saved;
    const auto queued =
        RequestWifiEnable(settings.wifi_enabled, settings.ActiveWifiMode(), source);
    return saved == CommandResult::OK ? queued : saved;
  }

  /// @brief 请求开始/停止 ESP-NOW 配对窗口 / Request starting or stopping ESP-NOW
  /// pairing.
  virtual CommandResult RequestEspNowPairing(bool enable, CommandSource source) = 0;

  /// @brief 由 NetService 发布最新网络与遥控状态 / Publish NetStatus from NetService.
  virtual void PublishNetStatus(const NetStatus& status) = 0;
};

}  // namespace power_meter
