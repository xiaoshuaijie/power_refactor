#include <cstring>
#include <initializer_list>
#include <limits>

#include "comms/net_service.hpp"
#include "comms/usb_console.hpp"
#include "test_harness.hpp"

namespace
{
using namespace power_meter;
using namespace power_meter::comms;

class Facade final : public IAppFacade
{
 public:
  SettingsData settings{};
  NetStatus net{};
  int updates = 0;
  int ui_count = 0;
  int alarms = 0;
  int pair_calls = 0;
  bool pairing = true;
  UiEvent ui{};
  CommandSource source = CommandSource::SYSTEM;
  CommandResult pair_result = CommandResult::OK;
  uint32_t NowMs() const override { return 1234; }
  PowerSnapshot GetPowerSnapshot() const override { return {}; }
  MonitorEvent GetMonitorEvent(MonitorInput, uint32_t) const override { return {}; }
  void GetWaveformSnapshot(WaveformSnapshot&) const override {}
  SettingsData GetSettings() const override { return settings; }
  NetStatus GetNetStatus() const override { return net; }
  DisplayStats GetDisplayStats() const override { return {}; }
  CommandResult SubmitCommand(const ControlCommand&) override
  {
    return CommandResult::REJECTED_FORBIDDEN;
  }
  CommandResult SubmitCommandAsync(const ControlCommand& cmd) override
  {
    return SubmitCommand(cmd);
  }
  void RequestEmergencyOff(CommandSource, uint32_t) override {}
  CommandResult UpdateSettings(const SettingsData& s, CommandSource src) override
  {
    ++updates;
    settings = s;
    source = src;
    return CommandResult::OK;
  }
  CommandResult UpdateCalibration(const CalibrationData&, CommandSource) override
  {
    return CommandResult::REJECTED_FORBIDDEN;
  }
  CommandResult ResetEnergy(CommandSource) override
  {
    return CommandResult::REJECTED_FORBIDDEN;
  }
  void PostUiEvent(const UiEvent& e) override
  {
    ++ui_count;
    ui = e;
  }
  bool PollUiEvent(UiEvent&) override { return false; }
  void PostAlarmEvent(const AlarmEvent& e) override
  {
    ++alarms;
    EXPECT_EQ(e.type, AlarmEventType::KEY_CLICK);
  }
  CommandResult RequestWifiEnable(bool, WifiMode, CommandSource) override
  {
    return CommandResult::REJECTED_FORBIDDEN;
  }
  CommandResult RequestEspNowPairing(bool enable, CommandSource src) override
  {
    ++pair_calls;
    EXPECT_TRUE(settings.espnow_paired);
    EXPECT_EQ(src, CommandSource::HTTP_API);
    pairing = enable;
    return pair_result;
  }
  void PublishNetStatus(const NetStatus&) override {}
};

void TestEscapingAndCredentials()
{
  char out[193] = {};
  const char expected[] = R"(\"\\\b\f\n\r\t\u0001\u001F)";
  EXPECT_EQ(json::EscapeString("\"\\\b\f\n\r\t\x01\x1f", out, sizeof(out)),
            sizeof(expected) - 1);
  EXPECT_EQ(std::strcmp(out, expected), 0);
  char ssid[34] = {};
  std::memset(ssid, 1, 32);
  EXPECT_EQ(json::EscapeString(ssid, out, sizeof(out)), 192U);
  EXPECT_EQ(std::strlen(out), 192U);
  for (unsigned i = 0; i < 32; ++i) EXPECT_EQ(std::strncmp(out + 6 * i, "\\u0001", 6), 0);
  char small[8] = {};
  std::memset(small, '!', sizeof(small));
  EXPECT_EQ(json::EscapeString("a\x01", small, 7), 1U);
  EXPECT_EQ(small[1], '\0');
  EXPECT_EQ(small[7], '!');
  EXPECT_EQ(json::EscapeString("\"", small, 1), 0U);
  EXPECT_EQ(small[0], '\0');
  EXPECT_EQ(json::EscapeString("test", nullptr, 0), 0U);
  const char escaped[] = R"({"ssid":"\u7535\ud83d\udd0c"})";
  EXPECT_TRUE(json::ExtractString(escaped, sizeof(escaped) - 1, "ssid", out, 8));
  EXPECT_EQ(std::strcmp(out, "\xE7\x94\xB5\xF0\x9F\x94\x8C"), 0);
  EXPECT_FALSE(json::ExtractString(escaped, sizeof(escaped) - 1, "ssid", out, 7));
  for (auto bad : {R"({"ssid":"\u0000"})", R"({"ssid":"\ud800"})",
                   R"({"ssid":"\ud800\u0041"})", R"({"ssid":"\udc00"})"})
    EXPECT_FALSE(json::ExtractString(bad, std::strlen(bad), "ssid", out, sizeof(out)));
  uint8_t mac[] = {0, 1, 10, 0xBB, 0xCD, 0xEF};
  json::FormatMacString(mac, out);
  EXPECT_EQ(std::strcmp(out, "00:01:0A:BB:CD:EF"), 0);
  EXPECT_FALSE(json::ValidateWifiCredentials(nullptr, true, nullptr));
  EXPECT_FALSE(json::ValidateWifiCredentials("", false, nullptr));
  EXPECT_TRUE(json::ValidateWifiCredentials("", true, ""));
  EXPECT_TRUE(json::ValidateWifiCredentials(ssid, false, nullptr));
  ssid[32] = 'a';
  EXPECT_FALSE(json::ValidateWifiCredentials(ssid, true, nullptr));
  char pass[66] = {};
  for (size_t i = 0; i <= 65; ++i)
  {
    std::memset(pass, 'p', i);
    EXPECT_EQ(json::ValidateWifiCredentials("ap", false, pass),
              i == 0 || (i >= 8 && i <= 64));
  }
}

void CheckFields(const char* out, const char* section,
                 std::initializer_list<const char*> keys)
{
  const char* start = out;
  const char* end = out + std::strlen(out);
  if (section)
  {
    EXPECT_TRUE(json::FindValue(out, std::strlen(out), section, start, end));
  }
  for (auto key : keys)
    EXPECT_TRUE(json::HasField(start, static_cast<size_t>(end - start), key));
}

template <typename Format>
void CheckLimits(Format format, char (&out)[3072])
{
  const size_t n = format(out, sizeof(out));
  EXPECT_TRUE(n > 0 && n < sizeof(out));
  if (!n || n >= sizeof(out)) return;
  EXPECT_EQ(std::strlen(out), n);
  EXPECT_TRUE(json::HasValidObjectBraces(out, n));
  EXPECT_EQ(format(nullptr, 0), 0U);
  EXPECT_EQ(format(out, 1), 0U);
  out[n] = '!';
  EXPECT_EQ(format(out, n), 0U);
  EXPECT_EQ(out[n], '!');
  EXPECT_EQ(format(out, n + 1), n);
  EXPECT_EQ(std::strlen(out), n);
}

void TestHttpContracts()
{
  char out[3072] = {};
  PowerSnapshot snap{};
  snap.sample.source = SensorType::INA226;
  snap.sample.shunt_voltage_v = 0.012345f;
  snap.sample.die_temp_c = std::numeric_limits<float>::quiet_NaN();
  snap.on_duration_ms = 61;
  snap.energy.valid_samples = 43;
  snap.energy.active_runtime_ms = 21;
  snap.energy.poll_hz = 25.5f;
  NetStatus net{};
  std::strcpy(net.ssid, "a\"b\\c\n");
  std::strcpy(net.mac, "a\"b\\c");
  net.remote.last_rssi = -60;
  net.remote.peer_mac[5] = 0xBC;
  net.remote.session_id = 999;
  const auto status = [&](char* buf, size_t cap)
  { return FormatHttpStatusJson(snap, net, DisplayRotation::DEG_270, buf, cap); };
  CheckLimits(status, out);
  CheckFields(out, nullptr,
              {"version", "board", "power", "meter", "net", "rotation", "monitor"});
  CheckFields(out, "power",
              {"state", "output_enabled", "enable_epoch", "last_source", "fault",
               "fault_code", "fault_peak", "fault_threshold", "condition_cleared",
               "local_confirmed", "buzzer_muted", "remote_lease_active",
               "remote_lease_remaining_ms", "on_duration_ms", "sensor_online"});
  CheckFields(out, "meter",
              {"valid", "seq", "bus_voltage_v", "current_a", "power_w", "die_temp_c",
               "has_die_temp", "sample_age_ms", "effective_hz", "charge_mah",
               "energy_mwh", "peak_v", "peak_i", "peak_p", "sensor", "shunt_voltage_v",
               "active_runtime_ms", "poll_hz", "valid_samples"});
  CheckFields(out, "net",
              {"wifi_enabled", "mode", "ip", "channel", "remote_paired", "remote_linked",
               "remote_mode", "mac", "ssid", "rssi", "sta_clients", "ap_running",
               "http_running", "espnow_ready", "pairing_active", "remote_mac",
               "remote_rssi", "remote_session_id"});
  EXPECT_TRUE(std::strstr(out, R"("ssid":"a\"b\\c\n")"));
  EXPECT_TRUE(std::strstr(out, R"("mac":"a\"b\\c")"));
  EXPECT_TRUE(std::strstr(out, "\"remote_mac\":\"00:00:00:00:00:BC\""));
  EXPECT_TRUE(std::strstr(out, "\"remote_rssi\":-60"));
  EXPECT_TRUE(std::strstr(out, "\"remote_session_id\":999"));
  EXPECT_TRUE(std::strstr(out, "\"rotation\":270"));
  EXPECT_TRUE(std::strstr(out, "\"die_temp_c\":null"));
  EXPECT_TRUE(std::strstr(out, "\"shunt_voltage_v\":0.012345"));
  EXPECT_FALSE(std::strstr(out, "pass"));
  std::memset(net.ssid, 1, 32);
  CheckLimits(status, out);
  SettingsData s{};
  std::strcpy(s.wifi_ap_ssid, "A\"P");
  std::strcpy(s.wifi_sta_ssid, "S\nT\\A");
  std::strcpy(s.wifi_ap_pass, "Secret-AP");
  std::strcpy(s.wifi_sta_pass, "Secret-STA");
  const auto settings = [&](char* buf, size_t cap)
  { return FormatHttpSettingsJson(s, buf, cap); };
  CheckLimits(settings, out);
  CheckFields(out, nullptr, {"version", "settings", "calibration"});
  CheckFields(out, "settings",
              {"ovp_v",
               "uvp_v",
               "uvp_enabled",
               "ocp_a",
               "otp_c",
               "remote_lease_ms",
               "buzzer_mute",
               "allow_remote_enable",
               "allow_remote_fault_clear",
               "remote_estop_lease_required",
               "wifi_mode",
               "espnow_channel",
               "rotation",
               "ap_ssid",
               "sta_ssid",
               "has_ap_pass",
               "has_sta_pass",
               "otp_ext_c",
               "ocp_debounce_ms",
               "ovp_debounce_ms",
               "uvp_debounce_ms",
               "sensor_stale_timeout_ms",
               "enable_min_interval_ms"});
  CheckFields(out, "calibration",
              {"shunt_gain", "voltage_gain", "current_offset_a", "voltage_offset_v"});
  EXPECT_TRUE(std::strstr(out, R"("ap_ssid":"A\"P")"));
  EXPECT_TRUE(std::strstr(out, R"("sta_ssid":"S\nT\\A")"));
  EXPECT_TRUE(std::strstr(out, "\"has_ap_pass\":true"));
  EXPECT_TRUE(std::strstr(out, "\"has_sta_pass\":true"));
  EXPECT_FALSE(std::strstr(out, "Secret-"));
  EXPECT_FALSE(std::strstr(out, "\"ap_pass\""));
  EXPECT_FALSE(std::strstr(out, "\"sta_pass\""));
  EXPECT_FALSE(std::strstr(out, "wifi_ap_pass"));
  EXPECT_FALSE(std::strstr(out, "wifi_sta_pass"));
  std::memset(s.wifi_sta_ssid, 1, 32);
  std::memset(s.wifi_ap_ssid, 1, 32);
  s.wifi_sta_pass[0] = '\0';
  CheckLimits(settings, out);
  EXPECT_TRUE(std::strstr(out, "\"has_sta_pass\":false"));
}

void TestDiagnostics()
{
  DisplayStats d{true, 2, 3, 25.5f, 40, 81, 1,  -2,
                 32,   5, 6, 7,     8,  9,  10, {11, 12, 13, 14}};
  d.gpio10_command = true;
  d.gpio10_level = 0;
  char out[3072] = {};
  for (bool usb : {true, false})
  {
    CheckLimits(
        [&](char* buf, size_t cap)
        {
          return FormatDiagnosticsJson(50, d, DisplayRotation::DEG_270, 77, usb, buf,
                                       cap);
        },
        out);
    const char* header =
        usb ? "{\"v\":1,\"request_id\":77,\"ok\":true," : "{\"version\":1,";
    EXPECT_EQ(std::strncmp(out, header, std::strlen(header)), 0);
    EXPECT_EQ(out[std::strlen(out) - 1], usb ? '\n' : '}');
    CheckFields(out, nullptr, {"uptime_ms",      "ready",         "mode",
                               "page",           "fps",           "frame_ms",
                               "frames",         "errors",        "last_error",
                               "failed_y",       "reset_reason",  "left_clicks",
                               "right_clicks",   "ui_stack_free", "input_stack_free",
                               "low_mask",       "low_samples",   "rotation",
                               "gpio10_command", "gpio10_level"});
    EXPECT_TRUE(std::strstr(out, "\"gpio10_command\":true,\"gpio10_level\":false"));
    EXPECT_TRUE(std::strstr(out, "\"low_samples\":[11,12,13,14],\"rotation\":270"));
    EXPECT_TRUE(std::strstr(out, "\"last_error\":-2"));
    EXPECT_FALSE(std::strstr(out, "pass"));
    auto off = d;
    off.gpio10_command = false;
    off.gpio10_level = 1;
    FormatDiagnosticsJson(50, off, DisplayRotation::DEG_90, 0, usb, out, sizeof(out));
    EXPECT_TRUE(std::strstr(out, "\"gpio10_command\":false,\"gpio10_level\":true"));
    off.gpio10_level = -1;
    FormatDiagnosticsJson(50, off, DisplayRotation::DEG_90, 0, usb, out, sizeof(out));
    EXPECT_TRUE(std::strstr(out, "\"gpio10_level\":null"));
  }
}

void TestActionsAndForget()
{
  Facade f;
  constexpr auto src = CommandSource::HTTP_API;
  const auto run = [&](const char* action)
  { return ExecuteDisplayAction(action, f, src); };
  EXPECT_EQ(run("rotate"), CommandResult::OK);
  EXPECT_EQ(f.settings.rotation, DisplayRotation::DEG_270);
  EXPECT_EQ(run("rotate"), CommandResult::OK);
  EXPECT_EQ(f.settings.rotation, DisplayRotation::DEG_90);
  EXPECT_EQ(f.updates, 2);
  EXPECT_EQ(f.ui_count, 0);
  EXPECT_EQ(f.source, src);
  EXPECT_EQ(run("beep"), CommandResult::OK);
  EXPECT_EQ(f.alarms, 1);
  const auto check = [&](const char* name, UiEventType type)
  {
    EXPECT_EQ(run(name), CommandResult::OK);
    EXPECT_EQ(f.ui.type, type);
    EXPECT_EQ(f.ui.source, src);
    EXPECT_EQ(f.ui.timestamp_ms, f.NowMs());
  };
  check("prev", UiEventType::PAGE_PREV);
  check("next", UiEventType::PAGE_NEXT);
  check("diag_on", UiEventType::ENTER_DIAGNOSTIC);
  check("diag_off", UiEventType::EXIT_DIAGNOSTIC);
  check("diag_toggle", UiEventType::TOGGLE_DIAGNOSTIC);
  check("reinit", UiEventType::REINIT_DISPLAY);
  EXPECT_EQ(run("invalid"), CommandResult::REJECTED_INVALID_ARG);
  EXPECT_EQ(run(nullptr), CommandResult::REJECTED_INVALID_ARG);
  EXPECT_EQ(f.ui_count, 6);
  f.settings.espnow_paired = true;
  f.settings.remote_estop_lease_required = true;
  std::memset(f.settings.espnow_peer_mac, 1, 6);
  std::memset(f.settings.espnow_lmk, 2, 16);
  f.pair_result = CommandResult::REJECTED_QUEUE_FULL;
  EXPECT_EQ(ForgetPairedRemote(f, src), CommandResult::REJECTED_QUEUE_FULL);
  EXPECT_TRUE(f.settings.espnow_paired);
  f.pair_result = CommandResult::OK;
  EXPECT_EQ(ForgetPairedRemote(f, src), CommandResult::OK);
  EXPECT_EQ(f.updates, 3);
  EXPECT_EQ(f.pair_calls, 2);
  EXPECT_FALSE(f.pairing);
  EXPECT_FALSE(f.settings.espnow_paired);
  EXPECT_FALSE(f.settings.remote_estop_lease_required);
  for (auto byte : f.settings.espnow_peer_mac) EXPECT_EQ(byte, 0);
  for (auto byte : f.settings.espnow_lmk) EXPECT_EQ(byte, 0);
}

void TestDeferredConfig()
{
  Facade f;
  f.settings.wifi_enabled = true;
  f.net.wifi_enabled = true;
  f.net.mode = WifiMode::AP;
  const auto apply = [&](const char* line, bool wifi_only)
  {
    ParsedCommand cmd{};
    ParseConfigJson(line, std::strlen(line), wifi_only, cmd);
    EXPECT_EQ(cmd.kind, wifi_only ? ParsedCmdKind::WIFI_SET : ParsedCmdKind::CFG_SET);
    WifiRequest plan{};
    EXPECT_EQ(ApplyConfig(cmd, f, CommandSource::HTTP_API, plan), CommandResult::OK);
    return plan;
  };
  EXPECT_FALSE(apply(R"({"rotation":270,"sta_ssid":"office"})", false).pending);
  EXPECT_EQ(f.settings.rotation, DisplayRotation::DEG_270);
  EXPECT_EQ(f.updates, 1);
  EXPECT_FALSE(apply(R"({"sta_ssid":"office"})", true).pending);
  EXPECT_EQ(f.updates, 1);
  auto plan = apply(R"({"ap_pass":"changed!"})", false);
  EXPECT_TRUE(plan.pending && plan.enable);
  EXPECT_EQ(plan.mode, WifiMode::AP);
  plan = apply(R"({"wifi_mode":"sta"})", false);
  EXPECT_TRUE(plan.pending && plan.enable);
  EXPECT_EQ(plan.mode, WifiMode::STA);
  f.net.mode = WifiMode::STA;
  plan = apply(R"({"sta_pass":"password"})", true);
  EXPECT_TRUE(plan.pending && plan.enable);
  EXPECT_EQ(plan.mode, WifiMode::STA);
  plan = apply(R"({"enabled":false})", true);
  EXPECT_TRUE(plan.pending && !plan.enable);
  EXPECT_EQ(plan.mode, WifiMode::OFF);
  EXPECT_EQ(f.settings.wifi_mode, WifiMode::STA);
  EXPECT_FALSE(f.settings.wifi_enabled);
  plan = apply(R"({"enabled":true})", true);
  EXPECT_TRUE(plan.enable && f.settings.wifi_enabled);
  EXPECT_EQ(plan.mode, WifiMode::STA);
  plan = apply(R"({"wifi_mode":"off"})", false);
  EXPECT_TRUE(plan.pending && !plan.enable);
  EXPECT_EQ(plan.mode, WifiMode::OFF);
  EXPECT_EQ(f.settings.wifi_mode, WifiMode::STA);
  EXPECT_EQ(f.settings.ActiveWifiMode(), WifiMode::OFF);
  plan = apply(R"({"enabled":true,"mode":"sta"})", true);
  EXPECT_EQ(f.settings.ActiveWifiMode(), WifiMode::STA);
  plan = apply(R"({"enabled":false,"mode":"off"})", true);
  EXPECT_FALSE(plan.enable || f.settings.wifi_enabled);
  EXPECT_EQ(f.settings.wifi_mode, WifiMode::STA);
}

void TestMonitorAndCalibration()
{
  ControlCommand cmd{};
  const char start[] = R"({"action":"start","power":100,"current":0})";
  EXPECT_TRUE(ParseMonitor(start, sizeof(start) - 1, cmd));
  EXPECT_EQ(cmd.type, CommandType::MONITOR_START);
  EXPECT_EQ(cmd.limits.power, 100.f);
  EXPECT_EQ(cmd.limits.voltage, -1.f);
  EXPECT_EQ(cmd.limits.current, 0.f);
  const char bad[] = R"({"action":"start","voltage":-1})";
  EXPECT_FALSE(ParseMonitor(bad, sizeof(bad) - 1, cmd));
  ParsedCommand cal{};
  const char partial[] = R"({"shunt_gain":1,"voltage_gain":"bad"})";
  ParseCalibration(partial, sizeof(partial) - 1, cal);
  EXPECT_EQ(cal.kind, ParsedCmdKind::INVALID);
}

void TestWifiAndHttpResults()
{
  Facade f;
  NetService service(f);
  EXPECT_EQ(service.RequestWifiEnable(true, WifiMode::OFF, 150),
            CommandResult::REJECTED_INVALID_ARG);
  EXPECT_EQ(service.RequestWifiEnable(true, WifiMode::AP), CommandResult::OK);
  EXPECT_EQ(service.RequestWifiEnable(true, WifiMode::STA, 150), CommandResult::OK);
  for (unsigned i = 0; i < 6; ++i)
    EXPECT_EQ(service.RequestWifiEnable(false, WifiMode::OFF, 150), CommandResult::OK);
  EXPECT_EQ(service.RequestWifiEnable(false, WifiMode::OFF),
            CommandResult::REJECTED_QUEUE_FULL);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::OK).code, 200);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_INVALID_ARG).code, 400);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_FORBIDDEN).code, 403);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_LOCAL_CONFIRM_REQ).code,
            403);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_FAULT_ACTIVE).code, 409);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_STALE_EPOCH).code, 409);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_QUEUE_FULL).code, 503);
  EXPECT_EQ(HttpStatusFromCommandResult(CommandResult::REJECTED_STORAGE_ERR).code, 503);
}
}  // namespace

int main()
{
  RUN_TEST(TestEscapingAndCredentials);
  RUN_TEST(TestHttpContracts);
  RUN_TEST(TestDiagnostics);
  RUN_TEST(TestActionsAndForget);
  RUN_TEST(TestDeferredConfig);
  RUN_TEST(TestMonitorAndCalibration);
  RUN_TEST(TestWifiAndHttpResults);
  return test_harness::Finish("comms_contract");
}
