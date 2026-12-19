#include "power_control.hpp"

#include <cmath>
#include <limits>

namespace power_meter
{

PowerControl::PowerControl(const PowerControlConfig& config,
                           const PowerControlHooks& hooks)
    : config_(config),
      hooks_(hooks),
      protection_(ProtectionConfig::IsValid(config.protection)
                      ? config.protection
                      : MakeDefaultSettings(config.board_variant).protection),
      allow_remote_enable_(config.allow_remote_enable),
      allow_remote_fault_clear_(config.allow_remote_fault_clear),
      buzzer_muted_(config.buzzer_muted),
      remote_lease_required_(config.remote_lease_required)
{
  if (config_.self_test_required_samples == 0U)
  {
    config_.self_test_required_samples = 1U;
  }
  if (config_.self_test_timeout_ms == 0U)
  {
    config_.self_test_timeout_ms = 2000U;
  }
  // Force hardware output OFF immediately on construction.
  ApplyHardwareOutput(false);
  PublishSnapshot(0U);
}

void PowerControl::RequestEmergencyOff(CommandSource source, uint32_t request_id) noexcept
{
  (void)request_id;
  emergency_off_source_.store(static_cast<uint8_t>(source), std::memory_order_relaxed);
  emergency_off_seq_.fetch_add(1U, std::memory_order_acq_rel);
  emergency_off_pending_.store(true, std::memory_order_release);
  if (hooks_.wake_control != nullptr)
  {
    hooks_.wake_control(hooks_.ctx);
  }
}

CommandResult PowerControl::EnqueueCommand(const ControlCommand& cmd,
                                           int8_t completion_slot,
                                           CommandGate* gate) noexcept
{
  // Every OFF / EMERGENCY_OFF request immediately triggers the atomic emergency-off
  // fast path so it can never be delayed by queued commands or rate limiting.
  if (cmd.type == CommandType::EMERGENCY_OFF &&
      cmd.source == CommandSource::ESPNOW_REMOTE)
  {
    // Sticky even if the normal command queue is full or another OFF overwrites source.
    remote_stop_pending_.store(true, std::memory_order_release);
  }
  if (cmd.type == CommandType::EMERGENCY_OFF ||
      (cmd.type == CommandType::SET_OUTPUT && !cmd.enabled))
  {
    RequestEmergencyOff(cmd.source, cmd.request_id);
  }

  QueuedCommand q{};
  q.cmd = cmd;
  q.captured_epoch = enable_epoch_.load(std::memory_order_acquire);
  q.captured_estop_seq = emergency_off_seq_.load(std::memory_order_acquire);
  q.completion_slot = completion_slot;
  q.gate = gate;

  if (!cmd_queue_.Put(q))
  {
    return CommandResult::REJECTED_QUEUE_FULL;
  }

  if (hooks_.wake_control != nullptr)
  {
    hooks_.wake_control(hooks_.ctx);
  }
  return CommandResult::OK;
}

bool PowerControl::PushSample(const MeterSample& sample,
                              const EnergyStats& energy) noexcept
{
  SamplePacket pkt{};
  pkt.sample = sample;
  pkt.energy = energy;
  const bool OK = sample_queue_.Push(pkt);
  if (OK && hooks_.wake_control != nullptr)
  {
    hooks_.wake_control(hooks_.ctx);
  }
  return OK;
}

void PowerControl::SetPolicy(bool allow_remote_enable,
                             bool allow_remote_fault_clear) noexcept
{
  allow_remote_enable_.store(allow_remote_enable, std::memory_order_release);
  allow_remote_fault_clear_.store(allow_remote_fault_clear, std::memory_order_release);
}

void PowerControl::Step(uint32_t now_ms)
{
  if (!boot_time_init_)
  {
    boot_time_init_ = true;
    boot_ms_ = now_ms;
  }

  // 1. Emergency-off always executes first with zero delay.
  HandlePendingEmergencyOff(now_ms);

  // 2. Drain sensor samples and evaluate instantaneous protections.
  SamplePacket pkt{};
  while (sample_queue_.Pop(pkt))
  {
    ProcessSample(pkt, now_ms);
    HandlePendingEmergencyOff(now_ms);
  }

  // 3. Evaluate time-based protections (self-test timeout, staleness, lease timeout).
  EvaluateTimeProtections(now_ms);

  // 4. Drain queued commands.
  QueuedCommand q{};
  while (cmd_queue_.Get(q))
  {
    HandlePendingEmergencyOff(now_ms);
    if (q.gate != nullptr && !q.gate->Begin())
    {
      continue;
    }
    const CommandResult RES =
        ExecuteCommand(q.cmd, q.captured_epoch, q.captured_estop_seq, true, now_ms);
    if (q.completion_slot >= 0 && hooks_.on_command_done != nullptr)
    {
      PublishSnapshot(now_ms);
      hooks_.on_command_done(hooks_.ctx, q.completion_slot, RES);
    }
  }

  // 5. Final emergency-off check before publishing snapshot.
  HandlePendingEmergencyOff(now_ms);

  // 6. Refresh live fault condition_cleared status when latched.
  if (state_ == PowerState::FAULT_LATCHED)
  {
    fault_.condition_cleared = IsFaultConditionCleared(fault_.code, now_ms);
  }

  // 7. Enforce hardware invariant: output may only be HIGH in PowerState::ON.
  if (state_ != PowerState::ON && output_enabled_)
  {
    ApplyHardwareOutput(false);
  }

  PublishSnapshot(now_ms);
}

CommandResult PowerControl::ProcessCommandImmediate(const ControlCommand& cmd,
                                                    uint32_t now_ms)
{
  if (!boot_time_init_)
  {
    boot_time_init_ = true;
    boot_ms_ = now_ms;
  }
  HandlePendingEmergencyOff(now_ms);
  const CommandResult RES = ExecuteCommand(cmd, 0U, 0U, false, now_ms);
  if (state_ == PowerState::FAULT_LATCHED)
  {
    fault_.condition_cleared = IsFaultConditionCleared(fault_.code, now_ms);
  }
  PublishSnapshot(now_ms);
  return RES;
}

PowerSnapshot PowerControl::GetSnapshot() const noexcept { return snapshot_.Get(); }

void PowerControl::ApplyHardwareOutput(bool enabled)
{
  output_enabled_ = enabled;
  if (hooks_.write_output != nullptr)
  {
    hooks_.write_output(hooks_.ctx, enabled);
  }
}

void PowerControl::ConfigureLease(bool required, bool reset_peer)
{
  if (remote_lease_required_ != required || reset_peer)
  {
    has_remote_heartbeat_ = false;
  }
  remote_lease_required_ = required;
}

void PowerControl::LatchRemoteStop(uint32_t now_ms)
{
  remote_stop_asserted_ = true;
  remote_stop_latched_ = true;
  remote_stop_ms_ = now_ms;
  has_remote_heartbeat_ = false;
  // Preserve an earlier protection fault until both conditions have cleared.
  if (state_ != PowerState::FAULT_LATCHED)
  {
    EnterFaultLatch(FaultCode::REMOTE_ESTOP, 0.0f, 0.0f, now_ms);
    last_control_source_ = CommandSource::ESPNOW_REMOTE;
  }
}

void PowerControl::HandlePendingEmergencyOff(uint32_t now_ms)
{
  if (!emergency_off_pending_.exchange(false, std::memory_order_acq_rel))
  {
    return;
  }

  if (remote_stop_pending_.exchange(false, std::memory_order_acq_rel))
  {
    LatchRemoteStop(now_ms);
    return;
  }

  const bool WAS_ON = (state_ == PowerState::ON) || output_enabled_;
  const CommandSource SRC =
      static_cast<CommandSource>(emergency_off_source_.load(std::memory_order_relaxed));

  ApplyHardwareOutput(false);
  enable_epoch_.fetch_add(1U, std::memory_order_acq_rel);
  last_control_source_ = SRC;
  last_transition_ms_ = now_ms;

  if (state_ == PowerState::ON)
  {
    state_ = PowerState::OFF;
  }

  // Reset protection debouncers on forced off.
  ocp_active_ = false;
  ovp_active_ = false;
  uvp_active_ = false;

  if (WAS_ON)
  {
    EmitAlarm(AlarmEventType::EMERGENCY_OFF, now_ms);
    EmitUiInterrupt(now_ms);
  }
}

MonitorEvent PowerControl::GetMonitorEvent(MonitorInput input,
                                           uint32_t number) const noexcept
{
  return history_[static_cast<size_t>(input)][number % MONITOR_HISTORY_SIZE].Get();
}

void PowerControl::FinishMonitor()
{
  CloseEvent(MonitorInput::POWER, monitor_.power);
  CloseEvent(MonitorInput::VOLTAGE, monitor_.voltage);
  CloseEvent(MonitorInput::CURRENT, monitor_.current);
  monitor_.running = false;
}

void PowerControl::CloseEvent(MonitorInput input, MonitorChannel& channel)
{
  if (!channel.above) return;
  channel.active.end_ms = monitor_tick_ - monitor_.origin_ms;
  if (channel.count == MONITOR_CAPACITY) monitor_.full = true;
  history_[static_cast<size_t>(input)][channel.count % MONITOR_HISTORY_SIZE].Store(
      channel.active);
  channel.above = false;
}

// Hold the previous reading until the next sample or stop. Exclude missing
// intervals without manufacturing another edge when a reading resumes.
void PowerControl::AdvanceMonitor(uint32_t time_ms, bool valid)
{
  const uint32_t dt = time_ms - monitor_tick_;
  if (static_cast<int32_t>(dt) >= 0)
  {
    if (monitor_valid_ && dt <= protection_.sensor_stale_timeout_ms)
    {
      monitor_.power.Advance(dt);
      monitor_.voltage.Advance(dt);
      monitor_.current.Advance(dt);
    }
    monitor_tick_ = time_ms;
  }
  monitor_valid_ = valid;
}

void PowerControl::Observe(MonitorInput input, MonitorChannel& c, float value,
                           float limit)
{
  if (value > c.peak) c.peak = value;
  if (limit < 0.f || value <= limit)
  {
    CloseEvent(input, c);
    return;
  }
  ++c.over_samples;
  if (!c.above)
  {
    c.active = {monitor_.session, ++c.count, monitor_tick_ - monitor_.origin_ms, 0U,
                value};
    c.above = true;
  }
  ++c.active.points;
  if (value > c.active.peak) c.active.peak = value;
}

void PowerControl::ProcessSample(const SamplePacket& pkt, uint32_t now_ms)
{
  latest_sample_ = pkt.sample;
  latest_energy_ = pkt.energy;

  if (monitor_.running)
  {
    AdvanceMonitor(pkt.sample.timestamp_ms, pkt.sample.valid);
    if (pkt.sample.valid)
    {
      ++monitor_.samples;
      const auto& limits = monitor_.limits;
      Observe(MonitorInput::POWER, monitor_.power, std::fabs(pkt.sample.power_w),
              limits.power);
      Observe(MonitorInput::VOLTAGE, monitor_.voltage, pkt.sample.bus_voltage_v,
              limits.voltage);
      Observe(MonitorInput::CURRENT, monitor_.current, std::fabs(pkt.sample.current_a),
              limits.current);
      if (monitor_.full) FinishMonitor();
    }
  }

  if (pkt.sample.valid)
  {
    has_valid_sample_ = true;
    sensor_online_ = true;
    last_valid_sample_ms_ = pkt.sample.timestamp_ms;

    if (state_ == PowerState::BOOT_SELF_TEST)
    {
      FaultCode bad_code = FaultCode::NONE;
      float bad_val = 0.0f;
      float bad_lim = 0.0f;
      if (HasAnyActiveHardFault(now_ms, bad_code, bad_val, bad_lim))
      {
        EnterFaultLatch(bad_code, bad_val, bad_lim, now_ms);
        return;
      }
      ++self_test_valid_count_;
      if (self_test_valid_count_ >= config_.self_test_required_samples)
      {
        // Self-test passed: transition to OFF (never auto-ON!).
        ApplyHardwareOutput(false);
        state_ = PowerState::OFF;
        last_control_source_ = CommandSource::SYSTEM;
        last_transition_ms_ = now_ms;
        enable_epoch_.fetch_add(1U, std::memory_order_acq_rel);
        EmitAlarm(AlarmEventType::BOOT_OK, now_ms);
      }
      return;
    }

    EvaluateSampleProtections(now_ms);
  }
  else
  {
    sensor_online_ = false;
    if (state_ == PowerState::ON)
    {
      const auto cause = pkt.sample.sensor_fault == FaultCode::NONE
                             ? FaultCode::SENSOR_OFFLINE
                             : pkt.sample.sensor_fault;
      EnterFaultLatch(cause, 0.0f, 0.0f, now_ms);
    }
    else if (state_ == PowerState::BOOT_SELF_TEST)
    {
      // Allow retries until self_test_timeout_ms expires.
      self_test_valid_count_ = 0U;
    }
  }
}

void PowerControl::EvaluateSampleProtections(uint32_t now_ms)
{
  if (state_ == PowerState::FAULT_LATCHED)
  {
    return;
  }

  // 1. Over-current protection (signed magnitude).
  const float ABS_CURRENT = std::fabs(latest_sample_.current_a);
  if (ABS_CURRENT > protection_.ocp_limit_a)
  {
    if (!ocp_active_)
    {
      ocp_active_ = true;
      ocp_start_ms_ = now_ms;
    }
    if (protection_.ocp_debounce_ms == 0U ||
        (now_ms - ocp_start_ms_) >= protection_.ocp_debounce_ms)
    {
      EnterFaultLatch(FaultCode::OVER_CURRENT, latest_sample_.current_a,
                      protection_.ocp_limit_a, now_ms);
      return;
    }
  }
  else
  {
    ocp_active_ = false;
  }

  // 2. Over-voltage protection.
  if (latest_sample_.bus_voltage_v > protection_.ovp_limit_v)
  {
    if (!ovp_active_)
    {
      ovp_active_ = true;
      ovp_start_ms_ = now_ms;
    }
    if (protection_.ovp_debounce_ms == 0U ||
        (now_ms - ovp_start_ms_) >= protection_.ovp_debounce_ms)
    {
      EnterFaultLatch(FaultCode::OVER_VOLTAGE, latest_sample_.bus_voltage_v,
                      protection_.ovp_limit_v, now_ms);
      return;
    }
  }
  else
  {
    ovp_active_ = false;
  }

  // 3. Under-voltage protection (active when enabled and load output is ON).
  if (state_ == PowerState::ON && protection_.uvp_enabled &&
      protection_.uvp_limit_v > 0.0f)
  {
    if (latest_sample_.bus_voltage_v < protection_.uvp_limit_v)
    {
      if (!uvp_active_)
      {
        uvp_active_ = true;
        uvp_start_ms_ = now_ms;
      }
      if (protection_.uvp_debounce_ms == 0U ||
          (now_ms - uvp_start_ms_) >= protection_.uvp_debounce_ms)
      {
        EnterFaultLatch(FaultCode::UNDER_VOLTAGE, latest_sample_.bus_voltage_v,
                        protection_.uvp_limit_v, now_ms);
        return;
      }
    }
    else
    {
      uvp_active_ = false;
    }
  }
  else
  {
    uvp_active_ = false;
  }

  // 4. Die over-temperature protection (distinct from external sensor).
  if (latest_sample_.has_die_temp &&
      latest_sample_.die_temp_c > protection_.otp_die_limit_c)
  {
    EnterFaultLatch(FaultCode::OVER_TEMP_DIE, latest_sample_.die_temp_c,
                    protection_.otp_die_limit_c, now_ms);
    return;
  }

  // 5. External over-temperature protection (distinct from die temperature).
  if (latest_sample_.has_ext_temp &&
      latest_sample_.ext_temp_c > protection_.otp_ext_limit_c)
  {
    EnterFaultLatch(FaultCode::OVER_TEMP_EXT, latest_sample_.ext_temp_c,
                    protection_.otp_ext_limit_c, now_ms);
    return;
  }
}

void PowerControl::EvaluateTimeProtections(uint32_t now_ms)
{
  if (has_remote_heartbeat_ && !IsRemoteLeaseAlive(now_ms))
  {
    has_remote_heartbeat_ = false;
  }
  if (state_ == PowerState::BOOT_SELF_TEST)
  {
    if ((now_ms - boot_ms_) >= config_.self_test_timeout_ms)
    {
      EnterFaultLatch(FaultCode::SELF_TEST_FAILED, static_cast<float>(now_ms - boot_ms_),
                      static_cast<float>(config_.self_test_timeout_ms), now_ms);
    }
    return;
  }

  if (state_ == PowerState::ON)
  {
    // Sensor staleness guard while energized.
    if (!IsSensorFresh(now_ms))
    {
      const uint32_t AGE =
          has_valid_sample_ ? (now_ms - last_valid_sample_ms_) : UINT32_MAX;
      EnterFaultLatch(FaultCode::SENSOR_STALE, static_cast<float>(AGE),
                      static_cast<float>(protection_.sensor_stale_timeout_ms), now_ms);
      return;
    }

    // Always-on remote lease guard while energized.
    if (remote_lease_required_ && !IsRemoteLeaseAlive(now_ms))
    {
      const uint32_t AGE =
          has_remote_heartbeat_ ? (now_ms - last_remote_heartbeat_ms_) : UINT32_MAX;
      EnterFaultLatch(FaultCode::REMOTE_LEASE_TIMEOUT, static_cast<float>(AGE),
                      static_cast<float>(protection_.remote_lease_timeout_ms), now_ms);
      return;
    }
  }
}

bool PowerControl::IsSensorFresh(uint32_t now_ms) const
{
  if (!has_valid_sample_ || !sensor_online_)
  {
    return false;
  }
  return (now_ms - last_valid_sample_ms_) <= protection_.sensor_stale_timeout_ms;
}

bool PowerControl::IsRemoteLeaseAlive(uint32_t now_ms) const
{
  if (!has_remote_heartbeat_)
  {
    return false;
  }
  return (now_ms - last_remote_heartbeat_ms_) <= protection_.remote_lease_timeout_ms;
}

bool PowerControl::HasAnyActiveHardFault(uint32_t now_ms, FaultCode& out_code,
                                         float& out_val, float& out_limit) const
{
  if (!IsSensorFresh(now_ms))
  {
    out_code = sensor_online_ ? FaultCode::SENSOR_STALE : FaultCode::SENSOR_OFFLINE;
    out_val = 0.0f;
    out_limit = static_cast<float>(protection_.sensor_stale_timeout_ms);
    return true;
  }
  if (std::fabs(latest_sample_.current_a) > protection_.ocp_limit_a)
  {
    out_code = FaultCode::OVER_CURRENT;
    out_val = latest_sample_.current_a;
    out_limit = protection_.ocp_limit_a;
    return true;
  }
  if (latest_sample_.bus_voltage_v > protection_.ovp_limit_v)
  {
    out_code = FaultCode::OVER_VOLTAGE;
    out_val = latest_sample_.bus_voltage_v;
    out_limit = protection_.ovp_limit_v;
    return true;
  }
  if (latest_sample_.has_die_temp &&
      latest_sample_.die_temp_c > protection_.otp_die_limit_c)
  {
    out_code = FaultCode::OVER_TEMP_DIE;
    out_val = latest_sample_.die_temp_c;
    out_limit = protection_.otp_die_limit_c;
    return true;
  }
  if (latest_sample_.has_ext_temp &&
      latest_sample_.ext_temp_c > protection_.otp_ext_limit_c)
  {
    out_code = FaultCode::OVER_TEMP_EXT;
    out_val = latest_sample_.ext_temp_c;
    out_limit = protection_.otp_ext_limit_c;
    return true;
  }
  return false;
}

bool PowerControl::IsFaultConditionCleared(FaultCode code, uint32_t now_ms) const
{
  if (remote_stop_latched_ && (remote_stop_asserted_ || !IsRemoteLeaseAlive(now_ms)))
  {
    return false;
  }
  FaultCode other_code = FaultCode::NONE;
  float other_val = 0.0f;
  float other_lim = 0.0f;
  if (HasAnyActiveHardFault(now_ms, other_code, other_val, other_lim))
  {
    return false;
  }

  switch (code)
  {
    case FaultCode::NONE:
    case FaultCode::REMOTE_ESTOP:
      return true;
    case FaultCode::OVER_CURRENT:
      return std::fabs(latest_sample_.current_a) <= protection_.ocp_limit_a;
    case FaultCode::OVER_VOLTAGE:
      return latest_sample_.bus_voltage_v <= protection_.ovp_limit_v;
    case FaultCode::UNDER_VOLTAGE:
      return !protection_.uvp_enabled || protection_.uvp_limit_v <= 0.0f ||
             latest_sample_.bus_voltage_v >= protection_.uvp_limit_v;
    case FaultCode::OVER_TEMP_DIE:
      return !latest_sample_.has_die_temp ||
             latest_sample_.die_temp_c <= protection_.otp_die_limit_c;
    case FaultCode::OVER_TEMP_EXT:
      return !latest_sample_.has_ext_temp ||
             latest_sample_.ext_temp_c <= protection_.otp_ext_limit_c;
    case FaultCode::SENSOR_OFFLINE:
    case FaultCode::SENSOR_OVERFLOW:
    case FaultCode::SENSOR_MEMORY:
    case FaultCode::SENSOR_ID:
    case FaultCode::SENSOR_STALE:
    case FaultCode::SELF_TEST_FAILED:
      return IsSensorFresh(now_ms);
    case FaultCode::REMOTE_LEASE_TIMEOUT:
      return !remote_lease_required_ || IsRemoteLeaseAlive(now_ms);
    default:
      return false;
  }
}

void PowerControl::EnterFaultLatch(FaultCode code, float trigger_value,
                                   float threshold_value, uint32_t now_ms)
{
  ApplyHardwareOutput(false);
  state_ = PowerState::FAULT_LATCHED;
  enable_epoch_.fetch_add(1U, std::memory_order_acq_rel);
  last_control_source_ = CommandSource::PROTECTION;
  last_transition_ms_ = now_ms;

  fault_.code = code;
  fault_.timestamp_ms = now_ms;
  fault_.trigger_value = trigger_value;
  fault_.threshold_value = threshold_value;
  fault_.condition_cleared = false;
  fault_.local_confirmed = false;

  ocp_active_ = false;
  ovp_active_ = false;
  uvp_active_ = false;

  EmitAlarm(AlarmEventType::FAULT_ALARM, now_ms);
  EmitUiInterrupt(now_ms);
}

CommandResult PowerControl::ExecuteCommand(const ControlCommand& cmd,
                                           uint32_t captured_epoch,
                                           uint32_t captured_estop_seq,
                                           bool check_capture, uint32_t now_ms)
{
  switch (cmd.type)
  {
    case CommandType::EMERGENCY_OFF:
    {
      if (cmd.source == CommandSource::ESPNOW_REMOTE)
      {
        // Queued stops have already run through the sticky mailbox.
        if (!check_capture)
        {
          LatchRemoteStop(now_ms);
        }
        return CommandResult::OK;
      }
      const bool WAS_ON = (state_ == PowerState::ON) || output_enabled_;
      ApplyHardwareOutput(false);
      enable_epoch_.fetch_add(1U, std::memory_order_acq_rel);
      last_control_source_ = cmd.source;
      last_transition_ms_ = now_ms;
      if (state_ == PowerState::ON)
      {
        state_ = PowerState::OFF;
      }
      if (WAS_ON)
      {
        EmitAlarm(AlarmEventType::EMERGENCY_OFF, now_ms);
        EmitUiInterrupt(now_ms);
      }
      return CommandResult::OK;
    }

    case CommandType::SET_OUTPUT:
    {
      if (!cmd.enabled)
      {
        // Turning OFF is ALWAYS unconditional and never rate-limited.
        const bool WAS_ON = (state_ == PowerState::ON) || output_enabled_;
        ApplyHardwareOutput(false);
        enable_epoch_.fetch_add(1U, std::memory_order_acq_rel);
        last_control_source_ = cmd.source;
        last_transition_ms_ = now_ms;
        if (state_ == PowerState::ON)
        {
          state_ = PowerState::OFF;
        }
        if (WAS_ON)
        {
          EmitAlarm(AlarmEventType::OUTPUT_OFF, now_ms);
        }
        return CommandResult::OK;
      }

      // --- Turning ON path (strictly guarded) ---
      const uint32_t CUR_EPOCH = enable_epoch_.load(std::memory_order_acquire);
      const uint32_t CUR_ESTOP_SEQ = emergency_off_seq_.load(std::memory_order_acquire);

      // Reject stale queued ON commands invalidated by an intervening OFF or E-stop.
      if (check_capture &&
          (captured_epoch != CUR_EPOCH || captured_estop_seq != CUR_ESTOP_SEQ))
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_STALE_EPOCH;
      }
      if (cmd.expected_epoch != 0U && cmd.expected_epoch != CUR_EPOCH)
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_STALE_EPOCH;
      }

      if (state_ == PowerState::FAULT_LATCHED)
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_FAULT_LATCHED;
      }
      if (state_ == PowerState::BOOT_SELF_TEST)
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_NOT_READY;
      }

      // Remote policy check.
      const bool IS_REMOTE = (cmd.source == CommandSource::USB_CONSOLE ||
                              cmd.source == CommandSource::HTTP_API ||
                              cmd.source == CommandSource::ESPNOW_REMOTE);
      if (IS_REMOTE && !allow_remote_enable_.load(std::memory_order_acquire))
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_FORBIDDEN;
      }

      if (state_ == PowerState::ON)
      {
        return CommandResult::OK;
      }

      // ON rate-limiting (applies ONLY to ON transitions, never to OFF).
      if (has_last_enable_ && protection_.enable_min_interval_ms > 0U &&
          (now_ms - last_enable_ms_) < protection_.enable_min_interval_ms)
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_RATE_LIMITED;
      }

      // Require fresh valid sensor before energizing load.
      if (!IsSensorFresh(now_ms))
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_NOT_READY;
      }

      // Pre-enable protection checks.
      FaultCode bad_code = FaultCode::NONE;
      float bad_val = 0.0f;
      float bad_lim = 0.0f;
      if (HasAnyActiveHardFault(now_ms, bad_code, bad_val, bad_lim))
      {
        EnterFaultLatch(bad_code, bad_val, bad_lim, now_ms);
        return CommandResult::REJECTED_FAULT_LATCHED;
      }

      if (protection_.uvp_enabled && protection_.uvp_limit_v > 0.0f &&
          latest_sample_.bus_voltage_v < protection_.uvp_limit_v)
      {
        EnterFaultLatch(FaultCode::UNDER_VOLTAGE, latest_sample_.bus_voltage_v,
                        protection_.uvp_limit_v, now_ms);
        return CommandResult::REJECTED_FAULT_LATCHED;
      }

      // If always-on E-stop lease is required, refuse energizing without live lease.
      if (remote_lease_required_ && !IsRemoteLeaseAlive(now_ms))
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_NOT_READY;
      }

      ApplyHardwareOutput(true);
      state_ = PowerState::ON;
      has_last_enable_ = true;
      last_enable_ms_ = now_ms;
      on_start_ms_ = now_ms;
      last_control_source_ = cmd.source;
      last_transition_ms_ = now_ms;
      EmitAlarm(AlarmEventType::OUTPUT_ON, now_ms);
      return CommandResult::OK;
    }

    case CommandType::CLEAR_FAULT:
    {
      if (state_ != PowerState::FAULT_LATCHED)
      {
        return CommandResult::OK;
      }

      fault_.condition_cleared = IsFaultConditionCleared(fault_.code, now_ms);
      if (!fault_.condition_cleared)
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_FAULT_ACTIVE;
      }

      const bool IS_LOCAL =
          (cmd.source == CommandSource::LOCAL_BUTTON ||
           cmd.source == CommandSource::LOCAL_UI || cmd.local_confirmed);
      if ((remote_stop_latched_ && cmd.source != CommandSource::LOCAL_BUTTON &&
           cmd.source != CommandSource::LOCAL_UI) ||
          (!IS_LOCAL && !allow_remote_fault_clear_.load(std::memory_order_acquire)))
      {
        EmitAlarm(AlarmEventType::REJECTED, now_ms);
        return CommandResult::REJECTED_LOCAL_CONFIRM_REQ;
      }

      // Clear latch to OFF (NEVER auto-ON; caller must issue a fresh ON request).
      ApplyHardwareOutput(false);
      state_ = PowerState::OFF;
      remote_stop_latched_ = false;
      fault_ = FaultRecord{};
      fault_.condition_cleared = true;
      fault_.local_confirmed = true;
      enable_epoch_.fetch_add(1U, std::memory_order_acq_rel);
      last_control_source_ = cmd.source;
      last_transition_ms_ = now_ms;
      EmitAlarm(AlarmEventType::FAULT_CLEARED, now_ms);
      return CommandResult::OK;
    }

    case CommandType::MONITOR_START:
      if (monitor_.running) return CommandResult::REJECTED_NOT_READY;
      monitor_ = {};
      monitor_.limits = cmd.limits;
      monitor_.session = cmd.param_u32 ? cmd.param_u32 : now_ms;
      monitor_.origin_ms = monitor_tick_ = now_ms;
      monitor_valid_ = false;
      monitor_.running = true;
      return CommandResult::OK;

    case CommandType::MONITOR_STOP:
      if (monitor_.running)
      {
        AdvanceMonitor(now_ms, false);
        FinishMonitor();
      }
      return CommandResult::OK;

    case CommandType::MONITOR_RESET:
      if (monitor_.running) return CommandResult::REJECTED_NOT_READY;
      monitor_ = {};
      return CommandResult::OK;

    case CommandType::MUTE_BUZZER:
    {
      // Muting buzzer NEVER clears FAULT_LATCHED or changes output state.
      buzzer_muted_ = cmd.enabled;
      return CommandResult::OK;
    }

    case CommandType::REMOTE_HEARTBEAT:
    {
      // Heartbeat ONLY renews lease; it NEVER enables output or clears fault latch.
      if (cmd.source != CommandSource::ESPNOW_REMOTE ||
          now_ms - cmd.timestamp_ms > protection_.remote_lease_timeout_ms ||
          (remote_stop_asserted_ &&
           static_cast<int32_t>(cmd.timestamp_ms - remote_stop_ms_) <= 0))
      {
        return CommandResult::REJECTED_NOT_READY;
      }
      remote_stop_asserted_ = false;
      has_remote_heartbeat_ = true;
      last_remote_heartbeat_ms_ = cmd.timestamp_ms;
      return CommandResult::OK;
    }

    case CommandType::REMOTE_LEASE_CONFIG:
    {
      ConfigureLease(cmd.enabled, cmd.reset_peer);
      if (cmd.param_u32 >= 200U && cmd.param_u32 <= 60000U)
      {
        protection_.remote_lease_timeout_ms = cmd.param_u32;
      }
      EvaluateTimeProtections(now_ms);
      return CommandResult::OK;
    }

    case CommandType::APPLY_SETTINGS:
    case CommandType::UPDATE_PROTECTION:
    {
      if (!ProtectionConfig::IsValid(cmd.protection))
      {
        return CommandResult::REJECTED_INVALID_ARG;
      }
      if (cmd.type == CommandType::APPLY_SETTINGS)
      {
        SetPolicy(cmd.allow_remote_enable, cmd.allow_remote_fault_clear);
        ConfigureLease(cmd.require_lease, cmd.reset_peer);
        buzzer_muted_ = cmd.enabled;
      }
      protection_ = cmd.protection;
      EvaluateTimeProtections(now_ms);
      if (state_ != PowerState::FAULT_LATCHED && state_ != PowerState::BOOT_SELF_TEST &&
          has_valid_sample_)
      {
        EvaluateSampleProtections(now_ms);
      }
      return CommandResult::OK;
    }

    default:
      return CommandResult::REJECTED_INVALID_ARG;
  }
}

void PowerControl::EmitAlarm(AlarmEventType type, uint32_t now_ms)
{
  if (hooks_.on_alarm != nullptr)
  {
    AlarmEvent ev{};
    ev.type = type;
    ev.timestamp_ms = now_ms;
    hooks_.on_alarm(hooks_.ctx, ev);
  }
}

void PowerControl::EmitUiInterrupt(uint32_t now_ms)
{
  if (hooks_.on_ui_event != nullptr)
  {
    UiEvent ev{};
    ev.type = UiEventType::FAULT_OR_ESTOP_INTERRUPT;
    ev.source = last_control_source_;
    ev.timestamp_ms = now_ms;
    hooks_.on_ui_event(hooks_.ctx, ev);
  }
}

void PowerControl::PublishSnapshot(uint32_t now_ms)
{
  PowerSnapshot snap{};
  snap.snapshot_seq = ++snapshot_seq_;
  snap.now_ms = now_ms;
  snap.board_variant = config_.board_variant;
  snap.state = state_;
  snap.output_enabled = output_enabled_;
  snap.enable_epoch = enable_epoch_.load(std::memory_order_relaxed);
  snap.last_control_source = last_control_source_;
  snap.last_transition_ms = last_transition_ms_;
  snap.on_duration_ms = (state_ == PowerState::ON) ? (now_ms - on_start_ms_) : 0U;
  snap.sample_age_ms = has_valid_sample_ ? (now_ms - last_valid_sample_ms_)
                                         : std::numeric_limits<uint32_t>::max();
  snap.sensor_online = sensor_online_;
  snap.buzzer_muted = buzzer_muted_;
  snap.remote_lease_active = remote_lease_required_ && IsRemoteLeaseAlive(now_ms);
  if (remote_lease_required_ && has_remote_heartbeat_)
  {
    const uint32_t ELAPSED = now_ms - last_remote_heartbeat_ms_;
    snap.remote_lease_remaining_ms = (ELAPSED < protection_.remote_lease_timeout_ms)
                                         ? (protection_.remote_lease_timeout_ms - ELAPSED)
                                         : 0U;
  }
  else
  {
    snap.remote_lease_remaining_ms = 0U;
  }
  snap.fault = fault_;
  snap.sample = latest_sample_;
  snap.energy = latest_energy_;
  snap.monitor = monitor_;
  snapshot_.Store(snap);
}

}  // namespace power_meter
