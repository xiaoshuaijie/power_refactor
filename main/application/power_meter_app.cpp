#include "power_meter_app.hpp"

#include <cstring>

#include "esp_random.h"
#include "esp_system.h"
#include "message.hpp"
#include "sdkconfig.h"
#include "timebase.hpp"

#if defined(CONFIG_POWER_METER_BOARD_PRO) && CONFIG_POWER_METER_BOARD_PRO
#include "INA228.hpp"
#else
#include "INA226.hpp"
#endif

namespace power_meter
{

namespace
{

PowerControlConfig MakeInitialPowerControlConfig(BoardVariant variant)
{
  PowerControlConfig cfg{};
  cfg.board_variant = variant;
  cfg.protection = MakeDefaultSettings(variant).protection;
  cfg.self_test_timeout_ms = 2000U;
  cfg.self_test_required_samples = 1U;
  cfg.allow_remote_enable = true;
  cfg.allow_remote_fault_clear = false;
  cfg.remote_lease_required = false;
  cfg.buzzer_muted = false;
  return cfg;
}

}  // namespace

StoredSettingsRecord LibXRSettingsBackend::MakeZeroRecord() noexcept
{
  StoredSettingsRecord rec;
  std::memset(static_cast<void*>(&rec), 0, sizeof(rec));
  return rec;
}

LibXRSettingsBackend::LibXRSettingsBackend(LibXR::Database& db, const char* key_name)
    : key_(db, (key_name != nullptr && key_name[0] != '\0') ? key_name : "cfg_v1",
           MakeZeroRecord())
{
}

bool LibXRSettingsBackend::ReadBlob(const char* key, void* dst, size_t len)
{
  (void)key;
  if (dst == nullptr || len != sizeof(StoredSettingsRecord))
  {
    return false;
  }
  if (key_.Load() != LibXR::ErrorCode::OK)
  {
    return false;
  }
  std::memcpy(dst, &key_.data_, sizeof(StoredSettingsRecord));
  return true;
}

bool LibXRSettingsBackend::WriteBlob(const char* key, const void* src, size_t len)
{
  (void)key;
  if (src == nullptr || len != sizeof(StoredSettingsRecord))
  {
    return false;
  }
  std::memcpy(static_cast<void*>(&key_.data_), src, sizeof(StoredSettingsRecord));
  return key_.Save() == LibXR::ErrorCode::OK;
}

PowerMeterApp::PowerMeterApp(const PowerMeterHardware& hw)
    : hw_(hw),
      settings_backend_(*hw.database, "cfg_v1"),
      settings_store_(settings_backend_,
                      SettingsStoreConfig{hw.board_variant, "cfg_v1", 2000U}),
      power_control_(
          MakeInitialPowerControlConfig(hw.board_variant),
          PowerControlHooks{this, &HookWriteOutput, &HookWakeControl, &HookControlAlarm,
                            &HookControlUiEvent, &HookCommandDone}),
      input_buzzer_(InputBuzzerConfig{10U, 1000U, 0.5f},
                    InputBuzzerHooks{this, &HookGetPowerState, &HookButtonEmergencyOff,
                                     &HookButtonEnableRequest, &HookButtonFaultClear,
                                     &HookButtonUiEvent, &HookSetBuzzerPwm}),
      ui_manager_(*hw.display, *this),
      usb_console_(*hw.usb_uart, *this),
      net_service_(*this)
{
  // Force hardware output OFF immediately before loading settings or starting tasks.
  if (hw_.power_en != nullptr)
  {
    hw_.power_en->Write(false);
  }
  if (hw_.buzzer_pwm != nullptr)
  {
    (void)hw_.buzzer_pwm->Disable();
  }
}

void PowerMeterApp::Start()
{
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
  {
    return;
  }

  // 1. Load validated persistent settings (falls back to safe defaults on mismatch).
  //    Only Wi-Fi may resume automatically. Load output always starts OFF.
  {
    LibXR::Mutex::LockGuard lock(settings_mutex_);
    (void)settings_store_.Load();
    const SettingsData& active = settings_store_.Get();
    active_settings_ = active;
    pending_cal_snapshot_.Store(active.calibration);
    // No tasks exist yet. Install the whole policy before accepting any command.
    const auto result = power_control_.ProcessCommandImmediate(
        MakeSettingsCommand(active, CommandSource::SYSTEM, true), NowMs());
    REQUIRE(result == CommandResult::OK);
  }

  archive_.Init(power_control_);

  // 2. Subscribe to board-specific LibXR sensor Topic before XROBOT_MAIN() runs.
  BindSensorTopic();

  // 3. Start tasks strictly ordered by priority (REALTIME -> MEDIUM -> LOW).
  control_thread_.Create(this, &ControlTaskEntry, "power_ctrl", 3072U,
                         LibXR::Thread::Priority::REALTIME);
  input_buzzer_thread_.Create(this, &InputBuzzerTaskEntry, "input_buzz", 2048U,
                              LibXR::Thread::Priority::MEDIUM);

  archive_thread_.Create(this, &ArchiveTask, "meter_log", 4096U,
                         LibXR::Thread::Priority::LOW);
  (void)ui_manager_.Start();
  usb_console_.Start(8192U, LibXR::Thread::Priority::LOW);
  net_service_.Start(6144U, LibXR::Thread::Priority::LOW);
}

void PowerMeterApp::BindSensorTopic()
{
#if defined(CONFIG_POWER_METER_BOARD_PRO) && CONFIG_POWER_METER_BOARD_PRO
  LibXR::Topic topic = LibXR::Topic::CreateTopic<INA228::Data>("ina228_data");
  auto cb = LibXR::Topic::Callback::Create(
      [](bool /*in_isr*/, PowerMeterApp* app, const INA228::Data& data)
      {
        if (app != nullptr)
        {
          app->OnIna228Sample(data.bus_voltage_v, data.shunt_voltage_v, data.current_a,
                              data.die_temperature_c, data.timestamp_ms, data.valid,
                              data.has_die_temp);
        }
      },
      this);
  topic.RegisterCallback(cb);
#else
  LibXR::Topic topic = LibXR::Topic::CreateTopic<INA226::Data>("ina226_data");
  auto cb = LibXR::Topic::Callback::Create(
      [](bool /*in_isr*/, PowerMeterApp* app, const INA226::Data& data)
      {
        if (app != nullptr)
        {
          app->OnIna226Sample(data.bus_voltage_v, data.shunt_voltage_v, data.current_a,
                              data.timestamp_ms, data.valid);
        }
      },
      this);
  topic.RegisterCallback(cb);
#endif
}

void PowerMeterApp::ApplyPendingSensorUpdates()
{
  if (pending_energy_reset_.exchange(false, std::memory_order_acq_rel))
  {
    sensor_adapter_.ResetEnergy();
  }
  CalibrationData cal{};
  if (pending_cal_snapshot_.LoadLatest(cal))
  {
    (void)sensor_adapter_.SetCalibration(cal);
  }
}

void PowerMeterApp::OnIna226Sample(float bus_v, float shunt_v, float current_a,
                                   uint32_t timestamp_ms, bool valid)
{
  ApplyPendingSensorUpdates();
  const MeterSample SAMPLE =
      sensor_adapter_.IngestIna226(bus_v, shunt_v, current_a, timestamp_ms, valid);
  const EnergyStats ENERGY = sensor_adapter_.GetEnergyStats();
  (void)power_control_.PushSample(SAMPLE, ENERGY);
}

void PowerMeterApp::OnIna228Sample(float bus_v, float shunt_v, float current_a,
                                   float die_temp_c, uint32_t timestamp_ms, bool valid,
                                   bool has_die_temp)
{
  // The upstream INA228 publishes once per attempted read, including invalid samples.
  sensor_adapter_.RecordPoll(timestamp_ms);
  ApplyPendingSensorUpdates();
  const MeterSample SAMPLE = sensor_adapter_.IngestIna228(
      bus_v, shunt_v, current_a, die_temp_c, timestamp_ms, valid, has_die_temp);
  const EnergyStats ENERGY = sensor_adapter_.GetEnergyStats();
  (void)power_control_.PushSample(SAMPLE, ENERGY);
}

void PowerMeterApp::ControlTaskEntry(PowerMeterApp* self)
{
  if (self != nullptr)
  {
    self->ControlTaskLoop();
  }
}

void PowerMeterApp::ControlTaskLoop()
{
  uint32_t last_wdt_feed_ms = NowMs();

  while (true)
  {
    (void)control_wake_sem_.Wait(10U);
    const uint32_t NOW = NowMs();
    power_control_.Step(NOW);

    // Feed hardware watchdog from REALTIME safety loop (non-blocking HAL write).
    if (hw_.watchdog != nullptr && (NOW - last_wdt_feed_ms) >= 250U)
    {
      (void)hw_.watchdog->Feed();
      last_wdt_feed_ms = NOW;
    }
  }
}

void PowerMeterApp::InputBuzzerTaskEntry(PowerMeterApp* self)
{
  if (self != nullptr)
  {
    self->InputBuzzerTaskLoop();
  }
}

void PowerMeterApp::InputBuzzerTaskLoop()
{
  while (true)
  {
    const bool LEFT_LEVEL = (hw_.btn_left != nullptr) ? hw_.btn_left->Read() : true;
    const bool MID_LEVEL = (hw_.btn_mid != nullptr) ? hw_.btn_mid->Read() : true;
    const bool RIGHT_LEVEL = (hw_.btn_right != nullptr) ? hw_.btn_right->Read() : true;

    input_buzzer_.SetMuted(power_control_.GetSnapshot().buzzer_muted);
    input_buzzer_.TickActiveLow(NowMs(), LEFT_LEVEL, MID_LEVEL, RIGHT_LEVEL);
    const bool RST_LEVEL = !hw_.lcd_reset_sense || hw_.lcd_reset_sense->Read();
    const bool levels[] = {LEFT_LEVEL, MID_LEVEL, RIGHT_LEVEL, RST_LEVEL};
    uint32_t mask = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
      if (!levels[i])
      {
        low_samples_[i].fetch_add(1, std::memory_order_relaxed);
        mask |= 1U << i;
      }
    }
    low_mask_.store(mask, std::memory_order_relaxed);
    LibXR::Thread::Sleep(10U);
  }
}

// --- PowerControl hooks ---

void PowerMeterApp::HookWriteOutput(void* ctx, bool enabled)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app != nullptr && app->hw_.power_en != nullptr)
  {
    app->hw_.power_en->Write(enabled);
  }
}

void PowerMeterApp::HookWakeControl(void* ctx)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app != nullptr)
  {
    app->control_wake_sem_.Post();
  }
}

void PowerMeterApp::HookControlAlarm(void* ctx, const AlarmEvent& ev)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app != nullptr)
  {
    app->input_buzzer_.PostAlarm(ev);
  }
}

void PowerMeterApp::HookControlUiEvent(void* ctx, const UiEvent& ev)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app != nullptr)
  {
    app->PostUiEvent(ev);
  }
}

void PowerMeterApp::HookCommandDone(void* ctx, int8_t slot, CommandResult res)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app == nullptr || slot < 0 || static_cast<size_t>(slot) >= SYNC_SLOT_COUNT)
  {
    return;
  }
  SyncSlot& s = app->sync_slots_[static_cast<size_t>(slot)];
  s.result.store(static_cast<uint8_t>(res), std::memory_order_release);
  s.done_sem.Post();
}

// --- InputBuzzer hooks ---

PowerState PowerMeterApp::HookGetPowerState(void* ctx)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app == nullptr)
  {
    return PowerState::OFF;
  }
  return app->GetPowerSnapshot().state;
}

void PowerMeterApp::HookButtonEmergencyOff(void* ctx)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app != nullptr)
  {
    app->RequestEmergencyOff(CommandSource::LOCAL_BUTTON, 0U);
  }
}

void PowerMeterApp::HookButtonEnableRequest(void* ctx)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app == nullptr)
  {
    return;
  }
  ControlCommand cmd{};
  cmd.type = CommandType::SET_OUTPUT;
  cmd.source = CommandSource::LOCAL_BUTTON;
  cmd.enabled = true;
  cmd.timestamp_ms = app->NowMs();
  (void)app->SubmitCommandAsync(cmd);
}

void PowerMeterApp::HookButtonFaultClear(void* ctx)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app == nullptr)
  {
    return;
  }
  ControlCommand cmd{};
  cmd.type = CommandType::CLEAR_FAULT;
  cmd.source = CommandSource::LOCAL_BUTTON;
  cmd.local_confirmed = true;
  cmd.timestamp_ms = app->NowMs();
  (void)app->SubmitCommandAsync(cmd);
}

void PowerMeterApp::HookButtonUiEvent(void* ctx, const UiEvent& ev)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app != nullptr)
  {
    if (ev.type == UiEventType::PAGE_PREV)
    {
      ++app->left_clicks_;
    }
    if (ev.type == UiEventType::PAGE_NEXT)
    {
      ++app->right_clicks_;
    }
    app->PostUiEvent(ev);
  }
}

void PowerMeterApp::HookSetBuzzerPwm(void* ctx, bool active, uint32_t freq_hz, float duty)
{
  auto* app = static_cast<PowerMeterApp*>(ctx);
  if (app == nullptr || app->hw_.buzzer_pwm == nullptr)
  {
    return;
  }
  if (!active || freq_hz == 0U)
  {
    (void)app->hw_.buzzer_pwm->SetDutyCycle(0.0f);
    (void)app->hw_.buzzer_pwm->Disable();
    return;
  }
  if (app->hw_.buzzer_pwm->SetConfig({freq_hz}) == LibXR::ErrorCode::OK)
  {
    (void)app->hw_.buzzer_pwm->SetDutyCycle(duty);
    (void)app->hw_.buzzer_pwm->Enable();
  }
}

// --- IAppFacade implementation ---

DisplayStats PowerMeterApp::GetDisplayStats() const
{
  auto d = ui_manager_.GetStats();
  d.reset_reason = esp_reset_reason();
  d.left_clicks = left_clicks_.load();
  d.right_clicks = right_clicks_.load();
  d.low_mask = low_mask_.load();
  for (unsigned i = 0; i < 4; ++i)
  {
    d.low_samples[i] = low_samples_[i].load();
  }
  d.ui_stack_free = uxTaskGetStackHighWaterMark(xTaskGetHandle("ui_manager"));
  d.input_stack_free = uxTaskGetStackHighWaterMark(xTaskGetHandle("input_buzz"));
  // Sample only on diagnostic requests. Discard a read spanning an output transition.
  const auto before = power_control_.GetSnapshot();
  d.gpio10_command = before.output_enabled;
  if (hw_.power_en && hw_.power_en_readable)
  {
    const bool level = hw_.power_en->Read();
    const auto after = power_control_.GetSnapshot();
    d.gpio10_command = after.output_enabled;
    if (before.output_enabled == after.output_enabled &&
        before.enable_epoch == after.enable_epoch)
    {
      d.gpio10_level = level ? 1 : 0;
    }
  }
  return d;
}

uint32_t PowerMeterApp::NowMs() const
{
  return static_cast<uint32_t>(LibXR::Timebase::GetMilliseconds());
}

PowerSnapshot PowerMeterApp::GetPowerSnapshot() const
{
  auto s = power_control_.GetSnapshot();
  s.monitor.storage_error = archive_.Failed();
  return s;
}

void PowerMeterApp::GetWaveformSnapshot(WaveformSnapshot& out) const
{
  sensor_adapter_.GetWaveformSnapshot(out);
}

SettingsData PowerMeterApp::GetSettings() const
{
  LibXR::Mutex::LockGuard lock(settings_mutex_);
  return active_settings_;
}

NetStatus PowerMeterApp::GetNetStatus() const { return net_status_snapshot_.Get(); }

void PowerMeterApp::ArchiveTask(PowerMeterApp* self)
{
  while (true)
  {
    LibXR::Thread::Sleep(50U);
    if (!self->archive_.Flush(self->power_control_, false, self->NowMs()) &&
        self->power_control_.GetSnapshot().monitor.running)
    {
      ControlCommand stop{};
      stop.type = CommandType::MONITOR_STOP;
      (void)self->SubmitControl(stop);
    }
  }
}

void PowerMeterApp::CheckpointMonitor()
{
  (void)archive_.Flush(power_control_, true, NowMs());
}

CommandResult PowerMeterApp::SubmitCommand(const ControlCommand& cmd)
{
  if (cmd.type != CommandType::MONITOR_START && cmd.type != CommandType::MONITOR_STOP &&
      cmd.type != CommandType::MONITOR_RESET)
    return SubmitControl(cmd);
  LibXR::Mutex::LockGuard lock(monitor_commands_);
  if (archive_.Failed() && cmd.type != CommandType::MONITOR_STOP)
    return CommandResult::REJECTED_STORAGE_ERR;
  ControlCommand request = cmd;
  if (cmd.type == CommandType::MONITOR_START)
  {
    const uint32_t previous = power_control_.GetSnapshot().monitor.session;
    do
    {
      request.param_u32 = esp_random();
    } while (!request.param_u32 || request.param_u32 == previous);
  }
  const auto result = SubmitControl(request);
  if (result != CommandResult::OK) return result;
  return archive_.Flush(power_control_, true, NowMs())
             ? CommandResult::OK
             : CommandResult::REJECTED_STORAGE_ERR;
}

CommandResult PowerMeterApp::SubmitControl(const ControlCommand& cmd)
{
  if (cmd.type == CommandType::RESET_ENERGY)
  {
    return ResetEnergy(cmd.source);
  }

  // Acquire a free synchronous completion slot.
  int8_t slot_idx = -1;
  for (size_t i = 0; i < SYNC_SLOT_COUNT; ++i)
  {
    if (sync_slots_[i].gate.Reserve())
    {
      slot_idx = static_cast<int8_t>(i);
      break;
    }
  }
  if (slot_idx < 0)
  {
    return CommandResult::REJECTED_QUEUE_FULL;
  }

  SyncSlot& slot = sync_slots_[static_cast<size_t>(slot_idx)];
  const CommandResult enqueued = power_control_.EnqueueCommand(cmd, slot_idx, &slot.gate);
  if (enqueued != CommandResult::OK)
  {
    slot.gate.Release();
    return enqueued;
  }

  if (slot.done_sem.Wait(200U) != LibXR::ErrorCode::OK)
  {
    if (slot.gate.Cancel())
    {
      // The consumer reclaims the slot without executing or posting.
      return CommandResult::REJECTED_TIMEOUT;
    }
    // Execution already committed. Drain this command's completion before reuse.
    // There is no I/O or waiting in the real-time command handler.
    const auto completed = slot.done_sem.Wait();
    REQUIRE(completed == LibXR::ErrorCode::OK);
  }
  const auto result =
      static_cast<CommandResult>(slot.result.load(std::memory_order_acquire));
  slot.gate.Release();
  return result;
}

CommandResult PowerMeterApp::SubmitCommandAsync(const ControlCommand& cmd)
{
  if (cmd.type == CommandType::RESET_ENERGY)
  {
    return ResetEnergy(cmd.source);
  }
  return power_control_.EnqueueCommand(cmd, -1);
}

void PowerMeterApp::RequestEmergencyOff(CommandSource source, uint32_t request_id)
{
  power_control_.RequestEmergencyOff(source, request_id);
}

CommandResult PowerMeterApp::UpdateSettings(const SettingsData& settings,
                                            CommandSource source)
{
  SettingsData normalized = SettingsStore::Canonicalize(settings);
  normalized.schema_version = SETTINGS_SCHEMA_VERSION;
  normalized.board_variant = hw_.board_variant;

  if (!SettingsData::IsValid(normalized, hw_.board_variant))
  {
    return CommandResult::REJECTED_INVALID_ARG;
  }

  LibXR::Mutex::LockGuard lock(settings_mutex_);
  const bool peer_changed =
      active_settings_.espnow_paired != normalized.espnow_paired ||
      std::memcmp(active_settings_.espnow_peer_mac, normalized.espnow_peer_mac, 6) != 0 ||
      std::memcmp(active_settings_.espnow_lmk, normalized.espnow_lmk, 16) != 0;
  const auto applied =
      SubmitCommand(MakeSettingsCommand(normalized, source, peer_changed));
  if (applied != CommandResult::OK)
  {
    return applied;
  }

  // Control has committed. Keep runtime readers consistent even on flash failure.
  if (std::memcmp(&active_settings_.calibration, &normalized.calibration,
                  sizeof(CalibrationData)) != 0)
  {
    pending_cal_snapshot_.Store(normalized.calibration);
  }
  active_settings_ = normalized;
  const bool saved = settings_store_.UpdateAndScheduleSave(normalized, NowMs());
  settings_dirty_hint_.store(settings_store_.IsDirty(), std::memory_order_release);
  net_service_.NotifySettingsChanged();
  return saved ? CommandResult::OK : CommandResult::REJECTED_STORAGE_ERR;
}

CommandResult PowerMeterApp::UpdateCalibration(const CalibrationData& cal,
                                               CommandSource source)
{
  if (!CalibrationData::IsValid(cal))
  {
    return CommandResult::REJECTED_INVALID_ARG;
  }
  SettingsData next = GetSettings();
  next.calibration = cal;
  return UpdateSettings(next, source);
}

CommandResult PowerMeterApp::ResetEnergy(CommandSource source)
{
  (void)source;
  pending_energy_reset_.store(true, std::memory_order_release);
  return CommandResult::OK;
}

void PowerMeterApp::PostUiEvent(const UiEvent& ev)
{
  if (ev.type == UiEventType::NONE)
  {
    return;
  }
  (void)ui_event_queue_.Put(ev);
}

bool PowerMeterApp::PollUiEvent(UiEvent& out) { return ui_event_queue_.Get(out); }

void PowerMeterApp::PostAlarmEvent(const AlarmEvent& ev) { input_buzzer_.PostAlarm(ev); }

CommandResult PowerMeterApp::RequestWifiEnable(bool enable, WifiMode mode,
                                               CommandSource source)
{
  (void)source;
  return net_service_.RequestWifiEnable(enable, mode);
}

CommandResult PowerMeterApp::RequestEspNowPairing(bool enable, CommandSource source)
{
  (void)source;
  return net_service_.RequestEspNowPairing(enable);
}

void PowerMeterApp::PublishNetStatus(const NetStatus& status)
{
  net_status_snapshot_.Store(status);
  // Safe LOW-priority context (NetService loop) to flush deferred NVS writes.
  FlushSettingsIfDue();
}

void PowerMeterApp::FlushSettingsIfDue()
{
  if (!settings_dirty_hint_.load(std::memory_order_acquire))
  {
    return;
  }
  LibXR::Mutex::LockGuard lock(settings_mutex_);
  (void)settings_store_.FlushIfDue(NowMs());
  settings_dirty_hint_.store(settings_store_.IsDirty(), std::memory_order_release);
}

}  // namespace power_meter
