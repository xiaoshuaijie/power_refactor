#include <cstdint>
#include <thread>
#include <vector>

#include "power_control.hpp"
#include "test_harness.hpp"

namespace
{

using namespace power_meter;

struct MockHarness
{
  bool hw_output = false;
  int write_count = 0;
  int wake_count = 0;
  int ui_interrupt_count = 0;
  AlarmEventType last_alarm = AlarmEventType::NONE;
  int8_t last_slot = -1;
  CommandResult last_slot_result = CommandResult::OK;

  static void WriteOutput(void* ctx, bool enabled)
  {
    auto* self = static_cast<MockHarness*>(ctx);
    self->hw_output = enabled;
    ++self->write_count;
  }

  static void WakeControl(void* ctx)
  {
    auto* self = static_cast<MockHarness*>(ctx);
    ++self->wake_count;
  }

  static void OnAlarm(void* ctx, const AlarmEvent& ev)
  {
    auto* self = static_cast<MockHarness*>(ctx);
    self->last_alarm = ev.type;
  }

  static void OnUiEvent(void* ctx, const UiEvent& ev)
  {
    auto* self = static_cast<MockHarness*>(ctx);
    if (ev.type == UiEventType::FAULT_OR_ESTOP_INTERRUPT)
    {
      ++self->ui_interrupt_count;
    }
  }

  static void OnCommandDone(void* ctx, int8_t slot, CommandResult res)
  {
    auto* self = static_cast<MockHarness*>(ctx);
    self->last_slot = slot;
    self->last_slot_result = res;
  }

  PowerControlHooks Hooks()
  {
    PowerControlHooks h{};
    h.ctx = this;
    h.write_output = &MockHarness::WriteOutput;
    h.wake_control = &MockHarness::WakeControl;
    h.on_alarm = &MockHarness::OnAlarm;
    h.on_ui_event = &MockHarness::OnUiEvent;
    h.on_command_done = &MockHarness::OnCommandDone;
    return h;
  }
};

MeterSample MakeGoodSample(uint32_t ts_ms, float v = 24.0f, float i = 2.0f,
                           float die_c = 35.0f, bool has_die = true)
{
  MeterSample s{};
  s.seq = 1U;
  s.timestamp_ms = ts_ms;
  s.bus_voltage_v = v;
  s.current_a = i;
  s.power_w = v * i;
  s.die_temp_c = die_c;
  s.has_die_temp = has_die;
  s.valid = true;
  s.source = SensorType::INA228;
  return s;
}

ControlCommand MakeSetOutput(bool enabled, CommandSource src,
                             uint32_t expected_epoch = 0U)
{
  ControlCommand cmd{};
  cmd.type = CommandType::SET_OUTPUT;
  cmd.source = src;
  cmd.enabled = enabled;
  cmd.expected_epoch = expected_epoch;
  return cmd;
}

ControlCommand MakeClearFault(CommandSource src, bool local_confirmed = false)
{
  ControlCommand cmd{};
  cmd.type = CommandType::CLEAR_FAULT;
  cmd.source = src;
  cmd.local_confirmed = local_confirmed;
  return cmd;
}

void BootToOff(PowerControl& ctrl, uint32_t t_ms = 100U)
{
  EXPECT_EQ(ctrl.GetState(), PowerState::BOOT_SELF_TEST);
  EXPECT_FALSE(ctrl.IsOutputEnabled());
  EXPECT_TRUE(ctrl.PushSample(MakeGoodSample(t_ms), EnergyStats{}));
  ctrl.Step(t_ms);
  EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
  EXPECT_FALSE(ctrl.IsOutputEnabled());
}

void TestBootSelfTestPassAndTimeout()
{
  // 1. Self-test pass transitions BOOT_SELF_TEST -> OFF (never auto-ON)
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.self_test_required_samples = 2U;
    cfg.self_test_timeout_ms = 1000U;
    PowerControl ctrl(cfg, h.Hooks());

    EXPECT_FALSE(h.hw_output);
    EXPECT_EQ(ctrl.GetState(), PowerState::BOOT_SELF_TEST);

    // ON rejected during BOOT_SELF_TEST
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 50U),
              CommandResult::REJECTED_NOT_READY);
    EXPECT_FALSE(h.hw_output);

    ctrl.PushSample(MakeGoodSample(100U), EnergyStats{});
    ctrl.Step(100U);
    EXPECT_EQ(ctrl.GetState(), PowerState::BOOT_SELF_TEST);

    ctrl.PushSample(MakeGoodSample(110U), EnergyStats{});
    ctrl.Step(110U);
    EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
    EXPECT_FALSE(h.hw_output);
    EXPECT_EQ(h.last_alarm, AlarmEventType::BOOT_OK);
  }

  // 2. Self-test timeout latches SELF_TEST_FAILED
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.self_test_timeout_ms = 500U;
    PowerControl ctrl(cfg, h.Hooks());

    ctrl.Step(0U);
    EXPECT_EQ(ctrl.GetState(), PowerState::BOOT_SELF_TEST);
    ctrl.Step(500U);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::SELF_TEST_FAILED);
    EXPECT_FALSE(h.hw_output);
  }
}

void TestUnconditionalImmediateOffAndRateLimitOnlyOnEnable()
{
  MockHarness h;
  PowerControlConfig cfg{};
  cfg.protection.enable_min_interval_ms = 300U;
  PowerControl ctrl(cfg, h.Hooks());
  BootToOff(ctrl, 1000U);

  // Test immediate OFF at 1 ms, 10 ms, 50 ms, and 299 ms after ON!
  const uint32_t off_delays[4] = {1U, 10U, 50U, 299U};
  uint32_t t = 1500U;
  for (uint32_t delay_ms : off_delays)
  {
    ctrl.PushSample(MakeGoodSample(t), EnergyStats{});
    ctrl.Step(t);
    EXPECT_EQ(
        ctrl.ProcessCommandImmediate(MakeSetOutput(true, CommandSource::LOCAL_BUTTON), t),
        CommandResult::OK);
    EXPECT_EQ(ctrl.GetState(), PowerState::ON);
    EXPECT_TRUE(h.hw_output);

    const uint32_t epoch_before = ctrl.GetEnableEpoch();
    const uint32_t t_off = t + delay_ms;
    ctrl.PushSample(MakeGoodSample(t_off), EnergyStats{});
    if (delay_ms == 1U || delay_ms == 50U)
    {
      // Via atomic RequestEmergencyOff fast path
      ctrl.RequestEmergencyOff(CommandSource::LOCAL_BUTTON, delay_ms);
      ctrl.Step(t_off);
    }
    else
    {
      // Via normal SET_OUTPUT(enabled=false) command
      EXPECT_EQ(ctrl.ProcessCommandImmediate(
                    MakeSetOutput(false, CommandSource::HTTP_API), t_off),
                CommandResult::OK);
    }
    EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
    EXPECT_FALSE(h.hw_output);
    EXPECT_FALSE(ctrl.IsOutputEnabled());
    EXPECT_TRUE(ctrl.GetEnableEpoch() > epoch_before);

    // Re-enabling within 300 ms MUST be rate-limited (only ON is rate-limited)
    if (delay_ms < 299U)
    {
      EXPECT_EQ(ctrl.ProcessCommandImmediate(
                    MakeSetOutput(true, CommandSource::LOCAL_BUTTON), t_off + 1U),
                CommandResult::REJECTED_RATE_LIMITED);
      EXPECT_FALSE(h.hw_output);
    }

    t += 400U;
  }
}

void TestEnableEpochRejectsStaleQueuedOnCommands()
{
  MockHarness h;
  PowerControlConfig cfg{};
  cfg.protection.enable_min_interval_ms = 0U;
  PowerControl ctrl(cfg, h.Hooks());
  BootToOff(ctrl, 100U);

  // Enqueue a valid ON command while OFF (captures current epoch & estop_seq)
  EXPECT_EQ(ctrl.EnqueueCommand(MakeSetOutput(true, CommandSource::HTTP_API), 3),
            CommandResult::OK);

  // Before Step() processes the queue, an emergency-off arrives!
  ctrl.RequestEmergencyOff(CommandSource::LOCAL_BUTTON, 99U);

  // Now Step() runs: E-stop executes first, bumping epoch; queued ON MUST be rejected!
  ctrl.PushSample(MakeGoodSample(110U), EnergyStats{});
  ctrl.Step(110U);
  EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(h.last_slot, 3);
  EXPECT_EQ(h.last_slot_result, CommandResult::REJECTED_STALE_EPOCH);

  // Explicit expected_epoch mismatch also rejected
  const uint32_t cur_epoch = ctrl.GetEnableEpoch();
  EXPECT_EQ(ctrl.ProcessCommandImmediate(
                MakeSetOutput(true, CommandSource::USB_CONSOLE, cur_epoch - 1U), 120U),
            CommandResult::REJECTED_STALE_EPOCH);
  EXPECT_FALSE(h.hw_output);

  // Matching expected_epoch succeeds
  EXPECT_EQ(ctrl.ProcessCommandImmediate(
                MakeSetOutput(true, CommandSource::USB_CONSOLE, cur_epoch), 130U),
            CommandResult::OK);
  EXPECT_TRUE(h.hw_output);
}

void TestAllProtectionsAndFaultLatchRecovery()
{
  // 1. OCP (including negative current magnitude + debounce)
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.protection.ocp_limit_a = 15.0f;
    cfg.protection.ocp_debounce_ms = 20U;
    cfg.protection.enable_min_interval_ms = 0U;
    PowerControl ctrl(cfg, h.Hooks());
    BootToOff(ctrl, 100U);

    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 100U),
              CommandResult::OK);
    EXPECT_TRUE(h.hw_output);

    // Negative -16 A starts debounce at t=110, still ON at t=120, trips at t=130
    ctrl.PushSample(MakeGoodSample(110U, 24.0f, -16.0f), EnergyStats{});
    ctrl.Step(110U);
    EXPECT_EQ(ctrl.GetState(), PowerState::ON);
    ctrl.PushSample(MakeGoodSample(120U, 24.0f, -16.0f), EnergyStats{});
    ctrl.Step(120U);
    EXPECT_EQ(ctrl.GetState(), PowerState::ON);
    ctrl.PushSample(MakeGoodSample(130U, 24.0f, -16.0f), EnergyStats{});
    ctrl.Step(130U);

    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_FALSE(h.hw_output);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::OVER_CURRENT);
    EXPECT_TRUE(h.ui_interrupt_count >= 1);

    // Repeated ON attempts MUST be rejected while latched
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 140U),
              CommandResult::REJECTED_FAULT_LATCHED);
    EXPECT_FALSE(h.hw_output);

    // Muting buzzer MUST NOT clear FAULT_LATCHED
    ControlCommand mute{};
    mute.type = CommandType::MUTE_BUZZER;
    mute.source = CommandSource::LOCAL_BUTTON;
    mute.enabled = true;
    EXPECT_EQ(ctrl.ProcessCommandImmediate(mute, 145U), CommandResult::OK);
    EXPECT_TRUE(ctrl.GetSnapshot().buzzer_muted);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);

    // Clear while current still > limit MUST fail with REJECTED_FAULT_ACTIVE
    EXPECT_EQ(
        ctrl.ProcessCommandImmediate(MakeClearFault(CommandSource::LOCAL_BUTTON), 150U),
        CommandResult::REJECTED_FAULT_ACTIVE);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);

    // Current returns to safe 0 A
    ctrl.PushSample(MakeGoodSample(160U, 24.0f, 0.0f), EnergyStats{});
    ctrl.Step(160U);
    EXPECT_TRUE(ctrl.GetFaultRecord().condition_cleared);
    EXPECT_EQ(ctrl.GetState(),
              PowerState::FAULT_LATCHED);  // Never auto-clears or auto-ON!

    // Remote clear without local confirm MUST fail with REJECTED_LOCAL_CONFIRM_REQ
    EXPECT_EQ(ctrl.ProcessCommandImmediate(MakeClearFault(CommandSource::HTTP_API), 170U),
              CommandResult::REJECTED_LOCAL_CONFIRM_REQ);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);

    // Local confirm clears fault -> transitions to OFF (NEVER auto-ON!)
    EXPECT_EQ(
        ctrl.ProcessCommandImmediate(MakeClearFault(CommandSource::LOCAL_BUTTON), 180U),
        CommandResult::OK);
    EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
    EXPECT_FALSE(h.hw_output);

    // Fresh ON request now succeeds
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 190U),
              CommandResult::OK);
    EXPECT_EQ(ctrl.GetState(), PowerState::ON);
    EXPECT_TRUE(h.hw_output);
  }

  // 2. OVP
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.protection.ovp_limit_v = 30.0f;
    PowerControl ctrl(cfg, h.Hooks());
    BootToOff(ctrl, 100U);
    ctrl.PushSample(MakeGoodSample(110U, 30.5f, 0.0f), EnergyStats{});
    ctrl.Step(110U);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::OVER_VOLTAGE);
  }

  // 3. UVP (only trips when uvp_enabled and ON)
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.protection.uvp_enabled = true;
    cfg.protection.uvp_limit_v = 10.0f;
    cfg.protection.uvp_debounce_ms = 0U;
    PowerControl ctrl(cfg, h.Hooks());
    BootToOff(ctrl, 100U);
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 100U),
              CommandResult::OK);
    ctrl.PushSample(MakeGoodSample(110U, 9.5f, 1.0f), EnergyStats{});
    ctrl.Step(110U);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::UNDER_VOLTAGE);
    EXPECT_FALSE(h.hw_output);
  }

  // 4. OTP Die vs OTP Ext
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.protection.otp_die_limit_c = 85.0f;
    cfg.protection.otp_ext_limit_c = 80.0f;
    PowerControl ctrl(cfg, h.Hooks());
    BootToOff(ctrl, 100U);
    ctrl.PushSample(MakeGoodSample(110U, 24.0f, 1.0f, 86.0f, true), EnergyStats{});
    ctrl.Step(110U);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::OVER_TEMP_DIE);

    // Recover & test external temp fault
    ctrl.PushSample(MakeGoodSample(120U, 24.0f, 1.0f, 40.0f, true), EnergyStats{});
    ctrl.Step(120U);
    EXPECT_EQ(
        ctrl.ProcessCommandImmediate(MakeClearFault(CommandSource::LOCAL_BUTTON), 120U),
        CommandResult::OK);

    MeterSample ext = MakeGoodSample(130U, 24.0f, 1.0f, 40.0f, true);
    ext.has_ext_temp = true;
    ext.ext_temp_c = 81.5f;
    ctrl.PushSample(ext, EnergyStats{});
    ctrl.Step(130U);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::OVER_TEMP_EXT);
  }

  // 5. Sensor stale & sensor offline while ON
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.protection.sensor_stale_timeout_ms = 250U;
    PowerControl ctrl(cfg, h.Hooks());
    BootToOff(ctrl, 100U);
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 100U),
              CommandResult::OK);
    ctrl.Step(350U);
    EXPECT_EQ(ctrl.GetState(), PowerState::ON);
    ctrl.Step(351U);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::SENSOR_STALE);
    EXPECT_FALSE(h.hw_output);

    // Reconnecting sensor MUST NOT auto-clear or auto-enable
    ctrl.PushSample(MakeGoodSample(400U), EnergyStats{});
    ctrl.Step(400U);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_FALSE(h.hw_output);
  }

  // 6. Remote lease timeout & heartbeat never auto-enables
  {
    MockHarness h;
    PowerControlConfig cfg{};
    cfg.remote_lease_required = true;
    cfg.protection.remote_lease_timeout_ms = 500U;
    PowerControl ctrl(cfg, h.Hooks());
    BootToOff(ctrl, 100U);

    // Cannot turn ON without active remote heartbeat lease
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::LOCAL_BUTTON), 100U),
              CommandResult::REJECTED_NOT_READY);
    EXPECT_FALSE(h.hw_output);

    // Heartbeat renews lease, MUST NOT auto-enable output!
    ControlCommand hb{};
    hb.type = CommandType::REMOTE_HEARTBEAT;
    hb.source = CommandSource::ESPNOW_REMOTE;
    hb.timestamp_ms = 200U;
    EXPECT_EQ(ctrl.ProcessCommandImmediate(hb, 200U), CommandResult::OK);
    EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
    EXPECT_FALSE(h.hw_output);

    // Explicit ON now succeeds
    ctrl.PushSample(MakeGoodSample(210U), EnergyStats{});
    ctrl.Step(210U);
    EXPECT_EQ(ctrl.ProcessCommandImmediate(
                  MakeSetOutput(true, CommandSource::ESPNOW_REMOTE), 210U),
              CommandResult::OK);
    EXPECT_TRUE(h.hw_output);

    // Keep sensor fresh, let remote lease expire (> 500 ms after t=200 -> t=701)
    ctrl.PushSample(MakeGoodSample(600U), EnergyStats{});
    ctrl.Step(600U);
    EXPECT_EQ(ctrl.GetState(), PowerState::ON);
    ctrl.PushSample(MakeGoodSample(701U), EnergyStats{});
    ctrl.Step(701U);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::REMOTE_LEASE_TIMEOUT);
    EXPECT_FALSE(h.hw_output);

    // New heartbeat arriving after timeout MUST NOT auto-clear or auto-enable
    hb.timestamp_ms = 750U;
    EXPECT_EQ(ctrl.ProcessCommandImmediate(hb, 750U), CommandResult::OK);
    EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
    EXPECT_FALSE(h.hw_output);
  }
}

void TestLeaseAndRemoteStop()
{
  MockHarness h;
  PowerControl ctrl({}, h.Hooks());
  ControlCommand cfg{};
  cfg.type = CommandType::REMOTE_LEASE_CONFIG;
  cfg.enabled = true;
  cfg.param_u32 = 500;
  ctrl.EnqueueCommand(cfg);
  ctrl.Step(0);
  BootToOff(ctrl);
  const auto on = MakeSetOutput(true, CommandSource::LOCAL_BUTTON);
  EXPECT_FALSE(ctrl.GetSnapshot().remote_lease_active);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(on, 110), CommandResult::REJECTED_NOT_READY);
  ControlCommand hb{};
  hb.type = CommandType::REMOTE_HEARTBEAT;
  hb.source = CommandSource::ESPNOW_REMOTE;
  hb.timestamp_ms = 120;
  ctrl.EnqueueCommand(hb);
  ctrl.Step(120);
  EXPECT_TRUE(ctrl.GetSnapshot().remote_lease_active);
  ctrl.EnqueueCommand(cfg);
  ctrl.Step(130);
  EXPECT_EQ(ctrl.GetSnapshot().remote_lease_remaining_ms, 490U);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(on, 140), CommandResult::OK);
  ControlCommand stop{};
  stop.type = CommandType::EMERGENCY_OFF;
  stop.source = CommandSource::ESPNOW_REMOTE;
  stop.param_u32 = static_cast<uint32_t>(FaultCode::REMOTE_ESTOP);
  ctrl.EnqueueCommand(stop);
  ctrl.Step(150);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::REMOTE_ESTOP);
  EXPECT_FALSE(ctrl.GetSnapshot().remote_lease_active);
  const auto clear = MakeClearFault(CommandSource::LOCAL_BUTTON, true);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(clear, 155),
            CommandResult::REJECTED_FAULT_ACTIVE);
  // A queued heartbeat received before the stop cannot count as a release.
  ctrl.ProcessCommandImmediate(hb, 160);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(clear, 165),
            CommandResult::REJECTED_FAULT_ACTIVE);
  ctrl.PushSample(MakeGoodSample(470), {});
  ctrl.Step(470);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(on, 471), CommandResult::REJECTED_FAULT_LATCHED);
  hb.timestamp_ms = 480;
  ctrl.EnqueueCommand(hb);
  ctrl.Step(480);
  EXPECT_EQ(ctrl.GetState(), PowerState::FAULT_LATCHED);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(MakeClearFault(CommandSource::HTTP_API), 490),
            CommandResult::REJECTED_LOCAL_CONFIRM_REQ);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(clear, 500), CommandResult::OK);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(on, 510), CommandResult::OK);
  // Saturate the normal command queue. The stop must still latch.
  for (int i = 0; i < 16; ++i) EXPECT_EQ(ctrl.EnqueueCommand(cfg), CommandResult::OK);
  EXPECT_EQ(ctrl.EnqueueCommand(stop), CommandResult::REJECTED_QUEUE_FULL);
  ctrl.Step(520);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::REMOTE_ESTOP);
  EXPECT_FALSE(ctrl.GetSnapshot().remote_lease_active);
}

void TestCommandTimeoutOwnership()
{
  MockHarness h;
  PowerControl ctrl({}, h.Hooks());
  BootToOff(ctrl);
  CommandGate gate;
  EXPECT_TRUE(gate.Reserve());
  const auto on = MakeSetOutput(true, CommandSource::LOCAL_BUTTON);
  EXPECT_EQ(ctrl.EnqueueCommand(on, 2, &gate), CommandResult::OK);
  EXPECT_TRUE(gate.Cancel());
  EXPECT_FALSE(gate.Reserve());
  ctrl.Step(310);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(h.last_slot, -1);
  EXPECT_TRUE(gate.Reserve());
  EXPECT_EQ(ctrl.EnqueueCommand(on, 2, &gate), CommandResult::OK);
  ctrl.Step(320);
  EXPECT_TRUE(h.hw_output);
  EXPECT_EQ(h.last_slot, 2);
  EXPECT_EQ(h.last_slot_result, CommandResult::OK);
  EXPECT_FALSE(gate.Cancel());
  EXPECT_FALSE(gate.Reserve());
  gate.Release();
  EXPECT_TRUE(gate.Reserve());
}

void TestCancelVersusBegin()
{
  CommandGate gate;
  constexpr unsigned N = 5000;
  std::atomic<unsigned> published{0};
  std::atomic<unsigned> finished{0};
  bool began = false;
  std::thread consumer(
      [&]
      {
        for (unsigned i = 1; i <= N; ++i)
        {
          while (published.load(std::memory_order_acquire) != i)
            std::this_thread::yield();
          began = gate.Begin();
          finished.store(i, std::memory_order_release);
        }
      });
  bool consistent = true;
  for (unsigned i = 1; i <= N; ++i)
  {
    if (!gate.Reserve()) consistent = false;
    published.store(i, std::memory_order_release);
    if (i % 2 == 0) std::this_thread::yield();
    const bool cancelled = gate.Cancel();
    while (finished.load(std::memory_order_acquire) != i) std::this_thread::yield();
    if (began == cancelled) consistent = false;
    if (began) gate.Release();
  }
  consumer.join();
  EXPECT_TRUE(consistent);
  EXPECT_TRUE(gate.Reserve());
}

void TestOverlappingFaultsAndRelease()
{
  MockHarness h;
  PowerControlConfig config{};
  config.allow_remote_fault_clear = true;
  PowerControl ctrl(config, h.Hooks());
  BootToOff(ctrl);
  ctrl.PushSample(MakeGoodSample(110, 24, 30), {});
  ctrl.Step(110);
  EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::OVER_CURRENT);
  ControlCommand stop{};
  stop.type = CommandType::EMERGENCY_OFF;
  stop.source = CommandSource::ESPNOW_REMOTE;
  ctrl.EnqueueCommand(stop);
  ctrl.RequestEmergencyOff(CommandSource::LOCAL_BUTTON);
  ctrl.PushSample(MakeGoodSample(120), {});
  ctrl.Step(120);
  EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::OVER_CURRENT);
  const auto clear = MakeClearFault(CommandSource::LOCAL_BUTTON, true);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(clear, 130),
            CommandResult::REJECTED_FAULT_ACTIVE);
  ControlCommand hb{};
  hb.type = CommandType::REMOTE_HEARTBEAT;
  hb.source = CommandSource::ESPNOW_REMOTE;
  hb.timestamp_ms = 145;
  ctrl.EnqueueCommand(hb);
  ctrl.Step(150);
  EXPECT_EQ(
      ctrl.ProcessCommandImmediate(MakeClearFault(CommandSource::HTTP_API, true), 160),
      CommandResult::REJECTED_LOCAL_CONFIRM_REQ);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(clear, 170), CommandResult::OK);
  EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
  // Ordinary remote OFF never demands a release heartbeat.
  ctrl.EnqueueCommand(MakeSetOutput(false, CommandSource::ESPNOW_REMOTE));
  ctrl.Step(180);
  EXPECT_EQ(ctrl.GetState(), PowerState::OFF);
  EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::NONE);
}

void TestWholePolicyOrNothing()
{
  MockHarness h;
  PowerControl ctrl({}, h.Hooks());
  BootToOff(ctrl);
  auto s = MakeDefaultSettings(BoardVariant::NORMAL_INA226);
  s.buzzer_muted = true;
  s.protection.ocp_limit_a = 5;
  s.allow_remote_enable = false;
  s.remote_estop_lease_required = true;
  const auto policy = MakeSettingsCommand(s, CommandSource::USB_CONSOLE, false);
  const auto on = MakeSetOutput(true, CommandSource::HTTP_API);
  ControlCommand noop{};
  noop.type = CommandType::MUTE_BUZZER;
  for (int i = 0; i < 16; ++i) EXPECT_EQ(ctrl.EnqueueCommand(noop), CommandResult::OK);
  EXPECT_EQ(ctrl.EnqueueCommand(policy), CommandResult::REJECTED_QUEUE_FULL);
  ctrl.Step(110);
  EXPECT_EQ(ctrl.GetProtectionConfig().ocp_limit_a, 20.0f);
  EXPECT_FALSE(ctrl.GetSnapshot().buzzer_muted);
  auto invalid = policy;
  invalid.protection.ocp_limit_a = 0;
  EXPECT_EQ(ctrl.ProcessCommandImmediate(invalid, 115),
            CommandResult::REJECTED_INVALID_ARG);
  EXPECT_FALSE(ctrl.GetSnapshot().buzzer_muted);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(on, 120), CommandResult::OK);
  EXPECT_EQ(ctrl.EnqueueCommand(policy, 4), CommandResult::OK);
  ctrl.Step(130);
  EXPECT_EQ(h.last_slot_result, CommandResult::OK);
  EXPECT_EQ(ctrl.GetProtectionConfig().ocp_limit_a, 5.0f);
  EXPECT_TRUE(ctrl.GetSnapshot().buzzer_muted);
  EXPECT_FALSE(h.hw_output);
  EXPECT_EQ(ctrl.GetFaultRecord().code, FaultCode::REMOTE_LEASE_TIMEOUT);
  EXPECT_FALSE(ctrl.GetSnapshot().remote_lease_active);
  ControlCommand hb{};
  hb.type = CommandType::REMOTE_HEARTBEAT;
  hb.source = CommandSource::ESPNOW_REMOTE;
  hb.timestamp_ms = 140;
  ctrl.EnqueueCommand(hb);
  ctrl.Step(150);
  EXPECT_EQ(ctrl.GetSnapshot().remote_lease_remaining_ms, 1490U);
  ctrl.EnqueueCommand(MakeSettingsCommand(s, CommandSource::SYSTEM, true));
  ctrl.Step(160);
  EXPECT_FALSE(ctrl.GetSnapshot().remote_lease_active);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(hb, 1700), CommandResult::REJECTED_NOT_READY);
}

void TestMonitor()
{
  MockHarness h;
  PowerControl ctrl({}, h.Hooks());
  ControlCommand cmd{};
  cmd.type = CommandType::MONITOR_START;
  cmd.limits = {48.f, 23.f, 2.f};
  EXPECT_EQ(ctrl.ProcessCommandImmediate(cmd, 0), CommandResult::OK);
  const auto sample = [&](unsigned t, float i, bool valid = true)
  {
    auto s = MakeGoodSample(t, 24, i);
    s.valid = valid;
    EXPECT_TRUE(ctrl.PushSample(s, {}));
    ctrl.Step(t);
  };
  sample(1, 3);
  sample(2, 4);
  sample(3, 0, false);
  sample(4, 3);
  EXPECT_EQ(ctrl.ProcessCommandImmediate(cmd, 4), CommandResult::REJECTED_NOT_READY);
  sample(5, 2);
  sample(6, -5);
  cmd.type = CommandType::MONITOR_STOP;
  EXPECT_EQ(ctrl.ProcessCommandImmediate(cmd, 7), CommandResult::OK);
  sample(8, 8);
  auto m = ctrl.GetSnapshot().monitor;
  EXPECT_EQ(m.samples, 5U);
  EXPECT_EQ(m.power.count, 2U);
  EXPECT_EQ(m.power.peak, 120.f);
  EXPECT_EQ(m.current.count, 2U);
  EXPECT_EQ(m.voltage.count, 1U);
  EXPECT_EQ(m.voltage.over_samples, 5U);
  EXPECT_EQ(m.voltage.over_ms, 5U);
  EXPECT_EQ(m.current.over_samples, 4U);
  EXPECT_EQ(m.current.over_ms, 4U);
  EXPECT_FALSE(m.current.above);
  const auto first = ctrl.GetMonitorEvent(MonitorInput::CURRENT, 1);
  EXPECT_EQ(first.start_ms, 1U);
  EXPECT_EQ(first.duration_ms, 3U);
  EXPECT_EQ(first.points, 3U);
  EXPECT_EQ(first.end_ms, 5U);
  EXPECT_EQ(first.peak, 4.f);
  const auto last = ctrl.GetMonitorEvent(MonitorInput::POWER, 2);
  EXPECT_EQ(last.start_ms, 6U);
  EXPECT_EQ(last.duration_ms, 1U);
  EXPECT_EQ(last.peak, 120.f);
  EXPECT_FALSE(m.running);
  EXPECT_FALSE(h.hw_output);
  cmd.type = CommandType::MONITOR_START;
  cmd.limits = {};
  EXPECT_EQ(ctrl.ProcessCommandImmediate(cmd, 9), CommandResult::OK);
  sample(10, 1);
  m = ctrl.GetSnapshot().monitor;
  EXPECT_EQ(m.power.count, 0U);
  EXPECT_EQ(m.power.peak, 24.f);
  EXPECT_EQ(m.power.over_samples, 0U);
  EXPECT_EQ(m.power.over_ms, 0U);
}

void TestMonitorCapacity()
{
  PowerControl ctrl({});
  ControlCommand start{};
  start.type = CommandType::MONITOR_START;
  start.limits.voltage = 4.f;
  EXPECT_EQ(ctrl.ProcessCommandImmediate(start, 1), CommandResult::OK);
  for (unsigned i = 0; i < MONITOR_CAPACITY * 2 + 4; ++i)
  {
    const uint32_t time = 2 + i * 10;
    ctrl.PushSample(MakeGoodSample(time, i % 2 == 0 ? 5.f : 4.f), {});
    ctrl.Step(time);
  }
  const auto m = ctrl.GetSnapshot().monitor;
  EXPECT_TRUE(m.full);
  EXPECT_FALSE(m.running);
  EXPECT_EQ(m.voltage.count, MONITOR_CAPACITY);
  EXPECT_EQ(m.voltage.over_samples, MONITOR_CAPACITY);
}

void TestMonitorHistoryWrap()
{
  PowerControl ctrl({});
  ControlCommand cmd{};
  cmd.type = CommandType::MONITOR_START;
  cmd.limits.voltage = 4.1f;
  const uint32_t origin = UINT32_MAX - 30;
  EXPECT_EQ(ctrl.ProcessCommandImmediate(cmd, origin), CommandResult::OK);
  const auto point = [&](uint32_t t, float v)
  {
    EXPECT_TRUE(ctrl.PushSample(MakeGoodSample(origin + t, v), {}));
    ctrl.Step(origin + t);
  };
  for (unsigned i = 0; i < 70; ++i)
  {
    point(40 * i + 1, 4.2f);
    point(40 * i + 11, 4.3f);
    point(40 * i + 30, 4.1f);
  }
  auto m = ctrl.GetSnapshot().monitor;
  EXPECT_EQ(m.voltage.count, 70U);
  EXPECT_EQ(m.voltage.over_samples, 140U);
  EXPECT_EQ(m.voltage.over_ms, 70U * 29U);
  auto e = ctrl.GetMonitorEvent(MonitorInput::VOLTAGE, 70);
  EXPECT_EQ(e.session, origin);
  EXPECT_EQ(e.number, 70U);
  EXPECT_EQ(e.start_ms, 2761U);
  EXPECT_EQ(e.duration_ms, 29U);
  EXPECT_EQ(e.peak, 4.3f);
  point(2800, 4.4f);
  point(3700, 4.5f);
  point(3717, 4.6f);
  m = ctrl.GetSnapshot().monitor;
  EXPECT_TRUE(m.voltage.above);
  EXPECT_EQ(m.voltage.active.duration_ms, 17U);
  EXPECT_EQ(m.voltage.active.peak, 4.6f);
  EXPECT_EQ(m.voltage.count, 71U);
}

}  // namespace

int main()
{
  RUN_TEST(TestMonitor);
  RUN_TEST(TestMonitorCapacity);
  RUN_TEST(TestMonitorHistoryWrap);
  RUN_TEST(TestCancelVersusBegin);
  RUN_TEST(TestOverlappingFaultsAndRelease);
  RUN_TEST(TestCommandTimeoutOwnership);
  RUN_TEST(TestWholePolicyOrNothing);
  RUN_TEST(TestLeaseAndRemoteStop);
  RUN_TEST(TestBootSelfTestPassAndTimeout);
  RUN_TEST(TestUnconditionalImmediateOffAndRateLimitOnlyOnEnable);
  RUN_TEST(TestEnableEpochRejectsStaleQueuedOnCommands);
  RUN_TEST(TestAllProtectionsAndFaultLatchRecovery);
  return test_harness::Finish("power_control");
}
