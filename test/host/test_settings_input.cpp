#include <cstdint>
#include <cstring>
#include <vector>

#include "input_buzzer.hpp"
#include "settings_store.hpp"
#include "test_harness.hpp"

namespace
{

using namespace power_meter;

class MockSettingsBackend : public ISettingsBackend
{
 public:
  bool has_blob = false;
  bool fail_writes = false;
  std::vector<uint8_t> storage;

  bool ReadBlob(const char*, void* dst, size_t len) override
  {
    if (!has_blob || storage.size() != len)
    {
      return false;
    }
    std::memcpy(dst, storage.data(), len);
    return true;
  }

  bool WriteBlob(const char*, const void* src, size_t len) override
  {
    if (fail_writes)
    {
      return false;
    }
    storage.resize(len);
    std::memcpy(storage.data(), src, len);
    has_blob = true;
    return true;
  }
};

void TestWifiReboot()
{
  for (const auto board : {BoardVariant::NORMAL_INA226, BoardVariant::PRO_INA228})
  {
    MockSettingsBackend backend;
    SettingsStoreConfig cfg{board, "cfg_v1", 2000U};
    SettingsStore store(backend, cfg);
    EXPECT_FALSE(store.Load());
    auto s = store.Get();
    EXPECT_EQ(s.ActiveWifiMode(), WifiMode::OFF);
    EXPECT_EQ(s.wifi_mode, WifiMode::AP);
    const auto reboot = [&]()
    {
      SettingsStore restored(backend, cfg);
      EXPECT_TRUE(restored.Load());
      return restored.Get();
    };
    s.SetWifi(true, WifiMode::AP);
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 1U));
    EXPECT_EQ(reboot().ActiveWifiMode(), WifiMode::AP);
    std::strcpy(s.wifi_sta_ssid, "lab");
    s.SetWifi(true, WifiMode::STA);
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 2U));
    EXPECT_EQ(reboot().ActiveWifiMode(), WifiMode::STA);
    std::strcpy(s.wifi_sta_pass, "test-only");
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 3U));
    EXPECT_EQ(std::strcmp(reboot().wifi_sta_pass, "test-only"), 0);
    s.SetWifi(false, WifiMode::OFF);
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 4U));
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 5U));
    EXPECT_EQ(store.WriteCount(), 4U);
    s = reboot();
    EXPECT_EQ(s.ActiveWifiMode(), WifiMode::OFF);
    EXPECT_EQ(s.wifi_mode, WifiMode::STA);
    EXPECT_EQ(std::strcmp(s.wifi_sta_ssid, "lab"), 0);
    s.wifi_mode = WifiMode::OFF;
    const auto legacy = SettingsStore::Canonicalize(s);
    EXPECT_EQ(legacy.wifi_mode, WifiMode::AP);
    EXPECT_FALSE(legacy.wifi_enabled);
  }
}

void TestSettingsStoreValidationDefaultsAndRateLimit()
{
  MockSettingsBackend backend;
  SettingsStoreConfig cfg{};
  cfg.board_variant = BoardVariant::NORMAL_INA226;
  cfg.min_save_interval_ms = 2000U;

  // 1. Empty storage falls back to safe Normal defaults (wifi off, never persists ON)
  {
    SettingsStore store(backend, cfg);
    EXPECT_FALSE(store.Load());
    EXPECT_TRUE(store.UsedDefaultsOnLoad());
    EXPECT_EQ(store.Get().board_variant, BoardVariant::NORMAL_INA226);
    EXPECT_FALSE(store.Get().wifi_enabled);
    EXPECT_NEAR(store.Get().protection.ocp_limit_a, 20.0, 1e-6);

    // First valid update commits immediately (!has_persisted_)
    SettingsData s = store.Get();
    s.protection.ocp_limit_a = 18.5f;
    s.rotation = DisplayRotation::DEG_270;
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 1000U));
    EXPECT_EQ(store.WriteCount(), 1U);
    EXPECT_FALSE(store.IsDirty());

    // Identical update does NOT cause flash wear
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 1100U));
    EXPECT_EQ(store.WriteCount(), 1U);
    EXPECT_FALSE(store.IsDirty());

    // Second distinct update within min_save_interval_ms is deferred (dirty=true)
    s.protection.ocp_limit_a = 17.0f;
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 1500U));
    EXPECT_EQ(store.WriteCount(), 1U);
    EXPECT_TRUE(store.IsDirty());

    // FlushIfDue before 2000 ms elapsed returns false and does not write
    EXPECT_FALSE(store.FlushIfDue(2999U));
    EXPECT_EQ(store.WriteCount(), 1U);
    EXPECT_TRUE(store.IsDirty());

    // FlushIfDue at >= 2000 ms commits cleanly
    EXPECT_TRUE(store.FlushIfDue(3000U));
    EXPECT_EQ(store.WriteCount(), 2U);
    EXPECT_FALSE(store.IsDirty());

    // Calibration commits even inside the rate limit, but identical writes do not.
    s.calibration.current_offset_a = 0.002283f;
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 3001U));
    EXPECT_TRUE(store.UpdateAndScheduleSave(s, 3002U));
    EXPECT_EQ(store.WriteCount(), 3U);
    EXPECT_FALSE(store.IsDirty());

    // Reject invalid settings (NaN/0 gain) without corrupting current settings
    SettingsData bad = s;
    bad.calibration.shunt_gain = 0.0f;
    EXPECT_FALSE(store.UpdateAndScheduleSave(bad, 4000U));
    EXPECT_NEAR(store.Get().protection.ocp_limit_a, 17.0, 1e-6);
  }

  // 2. Reload on matching Normal board succeeds
  {
    SettingsStore store(backend, cfg);
    EXPECT_TRUE(store.Load());
    EXPECT_FALSE(store.UsedDefaultsOnLoad());
    EXPECT_NEAR(store.Get().protection.ocp_limit_a, 17.0, 1e-6);
    EXPECT_EQ(store.Get().rotation, DisplayRotation::DEG_270);
    EXPECT_EQ(store.Get().calibration.current_offset_a, 0.002283f);
  }

  // 3. Loading Normal blob on Pro board MUST fail and fall back to safe Pro defaults
  {
    SettingsStoreConfig pro_cfg = cfg;
    pro_cfg.board_variant = BoardVariant::PRO_INA228;
    SettingsStore pro_store(backend, pro_cfg);
    EXPECT_FALSE(pro_store.Load());
    EXPECT_TRUE(pro_store.UsedDefaultsOnLoad());
    EXPECT_EQ(pro_store.Get().board_variant, BoardVariant::PRO_INA228);
    EXPECT_NEAR(pro_store.Get().protection.ocp_limit_a, 40.0, 1e-6);
    EXPECT_NEAR(pro_store.Get().protection.ovp_limit_v, 60.0, 1e-6);
  }

  // 4. Bit-flip corruption in stored blob rejected via CRC32 -> safe defaults
  {
    MockSettingsBackend corrupted = backend;
    corrupted.storage[corrupted.storage.size() / 2U] ^= 0x04U;
    SettingsStore store(corrupted, cfg);
    EXPECT_FALSE(store.Load());
    EXPECT_TRUE(store.UsedDefaultsOnLoad());
    EXPECT_NEAR(store.Get().protection.ocp_limit_a, 20.0, 1e-6);
  }

  // 5. Schema version mismatch rejected -> safe defaults
  {
    MockSettingsBackend wrong_ver = backend;
    StoredSettingsRecord rec{};
    std::memcpy(&rec, wrong_ver.storage.data(), sizeof(rec));
    rec.schema_version = SETTINGS_SCHEMA_VERSION + 1U;
    rec.data.schema_version = SETTINGS_SCHEMA_VERSION + 1U;
    rec.crc32 = SettingsStore::ComputeCrc32(&rec, offsetof(StoredSettingsRecord, crc32));
    std::memcpy(wrong_ver.storage.data(), &rec, sizeof(rec));
    SettingsStore store(wrong_ver, cfg);
    EXPECT_FALSE(store.Load());
    EXPECT_TRUE(store.UsedDefaultsOnLoad());
  }
}

struct MockInputHooks
{
  PowerState power_state = PowerState::OFF;
  int estop_count = 0;
  int enable_req_count = 0;
  int fault_clear_count = 0;
  std::vector<UiEventType> ui_events;
  bool pwm_active = false;
  uint32_t pwm_freq = 0U;
  int pwm_transitions = 0;

  static PowerState GetPowerState(void* ctx)
  {
    return static_cast<MockInputHooks*>(ctx)->power_state;
  }

  static void OnEmergencyOff(void* ctx)
  {
    auto* s = static_cast<MockInputHooks*>(ctx);
    ++s->estop_count;
    if (s->power_state == PowerState::ON)
    {
      s->power_state = PowerState::OFF;
    }
  }

  static void OnEnableRequest(void* ctx)
  {
    ++static_cast<MockInputHooks*>(ctx)->enable_req_count;
  }

  static void OnFaultClear(void* ctx)
  {
    ++static_cast<MockInputHooks*>(ctx)->fault_clear_count;
  }

  static void OnUiEvent(void* ctx, const UiEvent& ev)
  {
    static_cast<MockInputHooks*>(ctx)->ui_events.push_back(ev.type);
  }

  static void SetBuzzerPwm(void* ctx, bool active, uint32_t freq_hz, float)
  {
    auto* s = static_cast<MockInputHooks*>(ctx);
    s->pwm_active = active;
    s->pwm_freq = freq_hz;
    ++s->pwm_transitions;
  }

  InputBuzzerHooks Hooks()
  {
    InputBuzzerHooks h{};
    h.ctx = this;
    h.get_power_state = &MockInputHooks::GetPowerState;
    h.on_emergency_off = &MockInputHooks::OnEmergencyOff;
    h.on_enable_request = &MockInputHooks::OnEnableRequest;
    h.on_fault_clear_confirm = &MockInputHooks::OnFaultClear;
    h.on_ui_event = &MockInputHooks::OnUiEvent;
    h.set_buzzer_pwm = &MockInputHooks::SetBuzzerPwm;
    return h;
  }
};

void TestInputBuzzerStuckKeyDebounceAndGestures()
{
  MockInputHooks h;
  InputBuzzerConfig cfg{};
  cfg.debounce_ms = 10U;
  cfg.long_press_ms = 1000U;
  InputBuzzer ib(cfg, h.Hooks());

  // 1. Power-on stuck MID key guard (active-low: false = pressed, true = released)
  ib.TickActiveLow(0U, true, false, true);
  EXPECT_TRUE(ib.IsStuckAtBoot(ButtonId::MID));
  EXPECT_FALSE(ib.IsStuckAtBoot(ButtonId::LEFT));

  // Holding stuck key past long_press_ms MUST NOT trigger E-stop or enable
  for (uint32_t t = 10U; t <= 1500U; t += 10U)
  {
    ib.TickActiveLow(t, true, false, true);
  }
  EXPECT_EQ(h.estop_count, 0);
  EXPECT_EQ(h.enable_req_count, 0);

  // Release MID key for >= debounce_ms clears stuck guard without spurious events
  ib.TickActiveLow(1510U, true, true, true);
  EXPECT_TRUE(ib.IsStuckAtBoot(ButtonId::MID));
  ib.TickActiveLow(1520U, true, true, true);
  EXPECT_FALSE(ib.IsStuckAtBoot(ButtonId::MID));

  // 2. Bounce shorter than 10 ms MUST be ignored
  ib.TickActiveLow(1600U, false, true, true);
  ib.TickActiveLow(1605U, true, true, true);
  ib.TickActiveLow(1620U, true, true, true);
  EXPECT_TRUE(h.ui_events.empty());

  // 3. Left short press -> PAGE_PREV; Left 1 s hold -> ROTATE_TOGGLE (no PAGE_PREV on
  // release)
  ib.TickActiveLow(1700U, false, true, true);
  ib.TickActiveLow(1710U, false, true, true);  // debounced press
  ib.TickActiveLow(1800U, true, true, true);
  ib.TickActiveLow(1810U, true, true, true);  // debounced release
  EXPECT_TRUE(!h.ui_events.empty() && h.ui_events.back() == UiEventType::PAGE_PREV);

  h.ui_events.clear();
  ib.TickActiveLow(2000U, false, true, true);
  ib.TickActiveLow(2010U, false, true, true);  // press start = 2010
  ib.TickActiveLow(3000U, false, true, true);  // 990 ms -> not yet
  bool saw_rotate = false;
  for (auto ev : h.ui_events)
  {
    if (ev == UiEventType::ROTATE_TOGGLE)
    {
      saw_rotate = true;
    }
  }
  EXPECT_FALSE(saw_rotate);
  ib.TickActiveLow(3010U, false, true, true);  // 1000 ms -> fires ROTATE_TOGGLE
  for (auto ev : h.ui_events)
  {
    if (ev == UiEventType::ROTATE_TOGGLE)
    {
      saw_rotate = true;
    }
  }
  EXPECT_TRUE(saw_rotate);
  // Releasing after long press must NOT emit PAGE_PREV
  const size_t before_rel = h.ui_events.size();
  ib.TickActiveLow(3100U, true, true, true);
  ib.TickActiveLow(3110U, true, true, true);
  EXPECT_EQ(h.ui_events.size(), before_rel);

  // 4. Mid press while ON -> immediate E-stop, AND holding past 1 s MUST NOT re-enable!
  h.power_state = PowerState::ON;
  ib.TickActiveLow(4000U, true, false, true);
  ib.TickActiveLow(4010U, true, false, true);  // debounced press
  EXPECT_EQ(h.estop_count, 1);
  EXPECT_EQ(h.power_state, PowerState::OFF);
  for (uint32_t t = 4020U; t <= 5500U; t += 50U)
  {
    ib.TickActiveLow(t, true, false, true);
  }
  EXPECT_EQ(h.enable_req_count, 0);

  // Release MID, then press & hold MID for 1 s while OFF -> triggers enable request
  ib.TickActiveLow(5600U, true, true, true);
  ib.TickActiveLow(5610U, true, true, true);
  ib.TickActiveLow(5700U, true, false, true);
  ib.TickActiveLow(5710U, true, false, true);  // press start = 5710 (also calls E-stop)
  EXPECT_EQ(h.estop_count, 2);
  ib.TickActiveLow(6700U, true, false, true);  // 990 ms -> not yet
  EXPECT_EQ(h.enable_req_count, 0);
  ib.TickActiveLow(6710U, true, false, true);  // 1000 ms -> enable request!
  EXPECT_EQ(h.enable_req_count, 1);
  ib.TickActiveLow(6800U, true, true, true);
  ib.TickActiveLow(6810U, true, true, true);

  // 5. Right long press during FAULT_LATCHED -> separate fault clear confirm (not enable)
  h.power_state = PowerState::FAULT_LATCHED;
  ib.TickActiveLow(7000U, true, true, false);
  ib.TickActiveLow(7010U, true, true, false);
  ib.TickActiveLow(8010U, true, true, false);
  EXPECT_EQ(h.fault_clear_count, 1);
  EXPECT_EQ(h.enable_req_count, 1);  // unchanged
  ib.TickActiveLow(8100U, true, true, true);
  ib.TickActiveLow(8110U, true, true, true);

  // The INFO page consumes a single local confirmation per right-key hold.
  h.power_state = PowerState::OFF;
  h.ui_events.clear();
  ib.Tick(8200U, false, false, true);
  ib.Tick(8210U, false, false, true);
  ib.Tick(9200U, false, false, true);
  EXPECT_EQ(h.ui_events.size(), 1U);
  ib.Tick(9210U, false, false, true);
  ib.Tick(11210U, false, false, true);
  ib.Tick(11300U, false, false, false);
  ib.Tick(11310U, false, false, false);
  EXPECT_EQ(h.ui_events.size(), 2U);
  EXPECT_EQ(h.ui_events.back(), UiEventType::LOCAL_CONFIRM);
  EXPECT_EQ(h.fault_clear_count, 1);
  EXPECT_EQ(h.enable_req_count, 1);
}

void TestNonBlockingBuzzerSequencesAndMute()
{
  MockInputHooks h;
  InputBuzzer ib(InputBuzzerConfig{}, h.Hooks());

  // Initialize tick at t=0
  ib.Tick(0U, false, false, false);
  EXPECT_FALSE(ib.IsBuzzerPlaying());
  EXPECT_FALSE(h.pwm_active);

  // Post FAULT_ALARM (5 steps: 120ms@3200, 80ms@0, 120ms@3200, 80ms@0, 160ms@3200 =
  // 560ms)
  ib.PostAlarm({AlarmEventType::FAULT_ALARM, 100U});
  ib.Tick(100U, false, false, false);
  EXPECT_TRUE(ib.IsBuzzerPlaying());
  EXPECT_TRUE(h.pwm_active);
  EXPECT_EQ(h.pwm_freq, 3200U);

  // Lower-priority KEY_CLICK must NOT preempt FAULT_ALARM
  ib.PostAlarm({AlarmEventType::KEY_CLICK, 110U});
  ib.Tick(110U, false, false, false);
  EXPECT_EQ(h.pwm_freq, 3200U);

  // Step 1 (silence gap) at t=220..299
  ib.Tick(220U, false, false, false);
  EXPECT_TRUE(ib.IsBuzzerPlaying());
  EXPECT_FALSE(h.pwm_active);

  // Step 2 (tone) at t=300
  ib.Tick(300U, false, false, false);
  EXPECT_TRUE(h.pwm_active);
  EXPECT_EQ(h.pwm_freq, 3200U);

  // Only the owner task may touch the PWM output.
  ib.SetMuted(true);
  EXPECT_TRUE(h.pwm_active);
  ib.Tick(310U, false, false, false);
  EXPECT_FALSE(h.pwm_active);

  ib.SetMuted(false);
  EXPECT_FALSE(h.pwm_active);
  ib.Tick(320U, false, false, false);
  EXPECT_TRUE(h.pwm_active);
  ib.SetMuted(true);
  ib.Tick(330U, false, false, false);
  EXPECT_FALSE(h.pwm_active);

  // Pattern completes cleanly at t=660 (100 + 560)
  ib.Tick(660U, false, false, false);
  EXPECT_FALSE(ib.IsBuzzerPlaying());
  EXPECT_FALSE(h.pwm_active);
}

}  // namespace

int main()
{
  RUN_TEST(TestSettingsStoreValidationDefaultsAndRateLimit);
  RUN_TEST(TestWifiReboot);
  RUN_TEST(TestInputBuzzerStuckKeyDebounceAndGestures);
  RUN_TEST(TestNonBlockingBuzzerSequencesAndMute);
  return test_harness::Finish("settings_input");
}
