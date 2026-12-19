#pragma once

#include <atomic>
#include <cstdint>

#include "ST7789.hpp"
#include "app_types.hpp"
#include "comms/net_service.hpp"
#include "comms/usb_console.hpp"
#include "database.hpp"
#include "gpio.hpp"
#include "input_buzzer.hpp"
#include "latest_snapshot.hpp"
#include "libxr.hpp"
#include "monitor_archive.hpp"
#include "mutex.hpp"
#include "power_control.hpp"
#include "pwm.hpp"
#include "semaphore.hpp"
#include "sensor_adapter.hpp"
#include "settings_store.hpp"
#include "thread.hpp"
#include "uart.hpp"
#include "ui/ui_manager.hpp"
#include "watchdog.hpp"

namespace power_meter
{

/**
 * @brief LibXR::Database 到 ISettingsBackend 的适配层（基于 ESP32NvsFlashDatabase）。
 *        Adapter bridging LibXR::Database to SettingsStore's ISettingsBackend.
 */
class LibXRSettingsBackend final : public ISettingsBackend
{
 public:
  explicit LibXRSettingsBackend(LibXR::Database& db, const char* key_name = "cfg_v1");

  bool ReadBlob(const char* key, void* dst, size_t len) override;
  bool WriteBlob(const char* key, const void* src, size_t len) override;

 private:
  static StoredSettingsRecord MakeZeroRecord() noexcept;

  LibXR::Database::Key<StoredSettingsRecord> key_;
};

/**
 * @brief PowerMeterApp 所需硬件与板级引用 / Hardware references for PowerMeterApp.
 */
struct PowerMeterHardware
{
  BoardVariant board_variant = BoardVariant::NORMAL_INA226;
  LibXR::GPIO* power_en = nullptr;
  bool power_en_readable = false;
  LibXR::GPIO* btn_left = nullptr;
  LibXR::GPIO* btn_mid = nullptr;
  LibXR::GPIO* btn_right = nullptr;
  LibXR::GPIO* lcd_reset_sense = nullptr;
  LibXR::PWM* buzzer_pwm = nullptr;
  ST7789* display = nullptr;
  LibXR::UART* usb_uart = nullptr;
  LibXR::Database* database = nullptr;
  LibXR::Watchdog* watchdog = nullptr;
};

/**
 * @brief 功率计顶层应用集成器：装配 P1 传感适配、P2 安全控制/按键/设置、P3 UI、P4
 * 通信与看门狗。 Top-level application coordinator wiring P1 SensorAdapter, P2
 * PowerControl/ InputBuzzer/SettingsStore, P3 UIManager, P4 UsbConsole/NetService, and
 * Watchdog.
 */
class PowerMeterApp final : public IAppFacade
{
 public:
  explicit PowerMeterApp(const PowerMeterHardware& hw);

  PowerMeterApp(const PowerMeterApp&) = delete;
  PowerMeterApp& operator=(const PowerMeterApp&) = delete;

  /// @brief 加载持久化配置、订阅对应板型传感器 Topic 并启动全部优先级任务。
  ///        Load NVS settings, subscribe to board sensor topic, and launch all tasks.
  void Start();

  /// @brief 注入 INA226 传感器 Topic 回调数据 / Ingest INA226 sample from Topic callback.
  void OnIna226Sample(float bus_v, float shunt_v, float current_a, uint32_t timestamp_ms,
                      bool valid);

  /// @brief 注入 INA228 传感器 Topic 回调数据 / Ingest INA228 sample from Topic callback.
  void OnIna228Sample(float bus_v, float shunt_v, float current_a, float die_temp_c,
                      uint32_t timestamp_ms, bool valid, bool has_die_temp = true);

  // --- IAppFacade implementation ---
  uint32_t NowMs() const override;
  PowerSnapshot GetPowerSnapshot() const override;
  MonitorEvent GetMonitorEvent(MonitorInput input, uint32_t number) const override
  {
    const auto event = power_control_.GetMonitorEvent(input, number);
    if (event.number == number &&
        event.session == power_control_.GetSnapshot().monitor.session)
      return event;
    return archive_.Read(input, number);
  }
  void CheckpointMonitor() override;
  void GetWaveformSnapshot(WaveformSnapshot& out) const override;
  SettingsData GetSettings() const override;
  NetStatus GetNetStatus() const override;
  DisplayStats GetDisplayStats() const override;
  CommandResult SubmitCommand(const ControlCommand& cmd) override;
  CommandResult SubmitCommandAsync(const ControlCommand& cmd) override;
  void RequestEmergencyOff(CommandSource source, uint32_t request_id = 0U) override;
  CommandResult UpdateSettings(const SettingsData& settings,
                               CommandSource source) override;
  CommandResult UpdateCalibration(const CalibrationData& cal,
                                  CommandSource source) override;
  CommandResult ResetEnergy(CommandSource source) override;
  void PostUiEvent(const UiEvent& ev) override;
  bool PollUiEvent(UiEvent& out) override;
  void PostAlarmEvent(const AlarmEvent& ev) override;
  CommandResult RequestWifiEnable(bool enable, WifiMode mode,
                                  CommandSource source) override;
  CommandResult RequestEspNowPairing(bool enable, CommandSource source) override;
  void PublishNetStatus(const NetStatus& status) override;

 private:
  static constexpr size_t SYNC_SLOT_COUNT = 8U;

  struct SyncSlot
  {
    CommandGate gate;
    std::atomic<uint8_t> result{static_cast<uint8_t>(CommandResult::REJECTED_TIMEOUT)};
    LibXR::Semaphore done_sem{0};
  };

  static void ControlTaskEntry(PowerMeterApp* self);
  static void InputBuzzerTaskEntry(PowerMeterApp* self);
  void ControlTaskLoop();
  void InputBuzzerTaskLoop();

  // PowerControl hooks.
  static void HookWriteOutput(void* ctx, bool enabled);
  static void HookWakeControl(void* ctx);
  static void HookControlAlarm(void* ctx, const AlarmEvent& ev);
  static void HookControlUiEvent(void* ctx, const UiEvent& ev);
  static void HookCommandDone(void* ctx, int8_t slot, CommandResult res);

  // InputBuzzer hooks.
  static PowerState HookGetPowerState(void* ctx);
  static void HookButtonEmergencyOff(void* ctx);
  static void HookButtonEnableRequest(void* ctx);
  static void HookButtonFaultClear(void* ctx);
  static void HookButtonUiEvent(void* ctx, const UiEvent& ev);
  static void HookSetBuzzerPwm(void* ctx, bool active, uint32_t freq_hz, float duty);

  void BindSensorTopic();
  void ApplyPendingSensorUpdates();
  void FlushSettingsIfDue();

  PowerMeterHardware hw_{};

  LibXRSettingsBackend settings_backend_;
  SettingsStore settings_store_;
  mutable LibXR::Mutex settings_mutex_{};
  SettingsData active_settings_{};
  std::atomic<bool> settings_dirty_hint_{false};

  SensorAdapter sensor_adapter_{};
  // Writers serialized by settings_mutex_, only the sensor task consumes.
  LibXR::LatestSnapshot<CalibrationData> pending_cal_snapshot_{CalibrationData{}};
  std::atomic<bool> pending_energy_reset_{false};

  PowerControl power_control_;
  MonitorArchive archive_{};
  LibXR::Thread archive_thread_{};
  LibXR::Mutex monitor_commands_{};
  static void ArchiveTask(PowerMeterApp* self);
  CommandResult SubmitControl(const ControlCommand& cmd);
  InputBuzzer input_buzzer_;

  AtomicSlotQueue<UiEvent, 24U> ui_event_queue_{};
  LatestSnapshot<NetStatus> net_status_snapshot_{};

  SyncSlot sync_slots_[SYNC_SLOT_COUNT]{};

  LibXR::Semaphore control_wake_sem_{0};
  LibXR::Thread control_thread_{};
  LibXR::Thread input_buzzer_thread_{};
  std::atomic<uint32_t> left_clicks_{0}, right_clicks_{0};
  std::atomic<uint32_t> low_samples_[4]{};
  std::atomic<uint32_t> low_mask_{0};

  ui::UIManager ui_manager_;
  comms::UsbConsole usb_console_;
  comms::NetService net_service_;

  std::atomic<bool> started_{false};
};

}  // namespace power_meter
