#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "comms/usb_console.hpp"
#include "test_harness.hpp"

namespace
{

using namespace power_meter;
using namespace power_meter::comms;

class MockFacade : public IAppFacade
{
 public:
  uint32_t now_ms = 1000U;
  PowerSnapshot snap{};
  WaveformSnapshot wf{};
  SettingsData settings = MakeDefaultSettings(BoardVariant::NORMAL_INA226);
  NetStatus net{};

  int estop_calls = 0;
  ControlCommand last_cmd{};
  CommandResult next_cmd_result = CommandResult::OK;
  int wifi_calls = 0;
  int settings_calls = 0;
  int pairing_calls = 0;
  CommandResult settings_result = CommandResult::OK;
  bool wifi_requested = false;
  WifiMode wifi_requested_mode = WifiMode::OFF;
  bool pairing_requested = false;
  UiEvent last_ui_event{};
  AlarmEvent last_alarm{};

  uint32_t NowMs() const override { return now_ms; }
  PowerSnapshot GetPowerSnapshot() const override { return snap; }
  MonitorEvent GetMonitorEvent(MonitorInput, uint32_t n) const override
  {
    return {snap.monitor.session, n, UINT32_MAX, UINT32_MAX,
            std::numeric_limits<float>::max()};
  }
  void GetWaveformSnapshot(WaveformSnapshot& out) const override { out = wf; }
  SettingsData GetSettings() const override { return settings; }
  NetStatus GetNetStatus() const override { return net; }
  DisplayStats GetDisplayStats() const override
  {
    return {true, 1, 4, 31.5f, 32, 80, 1, -12, 16};
  }

  CommandResult SubmitCommand(const ControlCommand& cmd) override
  {
    last_cmd = cmd;
    if (next_cmd_result == CommandResult::OK && cmd.type == CommandType::SET_OUTPUT)
    {
      snap.output_enabled = cmd.enabled;
      snap.state = cmd.enabled ? PowerState::ON : PowerState::OFF;
    }
    return next_cmd_result;
  }

  CommandResult SubmitCommandAsync(const ControlCommand& cmd) override
  {
    return SubmitCommand(cmd);
  }

  void RequestEmergencyOff(CommandSource, uint32_t) override
  {
    ++estop_calls;
    snap.output_enabled = false;
    snap.state = PowerState::OFF;
  }

  CommandResult UpdateSettings(const SettingsData& s, CommandSource) override
  {
    ++settings_calls;
    if (settings_result == CommandResult::OK ||
        settings_result == CommandResult::REJECTED_STORAGE_ERR)
      settings = s;
    return settings_result;
  }

  CommandResult UpdateCalibration(const CalibrationData& cal, CommandSource) override
  {
    settings.calibration = cal;
    return CommandResult::OK;
  }

  CommandResult ResetEnergy(CommandSource) override
  {
    snap.energy.mah = 0.0;
    snap.energy.mwh = 0.0;
    return CommandResult::OK;
  }

  void PostUiEvent(const UiEvent& ev) override { last_ui_event = ev; }
  bool PollUiEvent(UiEvent&) override { return false; }
  void PostAlarmEvent(const AlarmEvent& ev) override { last_alarm = ev; }

  CommandResult RequestWifiEnable(bool enable, WifiMode mode, CommandSource) override
  {
    ++wifi_calls;
    wifi_requested = enable;
    wifi_requested_mode = mode;
    net.wifi_enabled = enable;
    net.mode = enable ? mode : WifiMode::OFF;
    return CommandResult::OK;
  }

  CommandResult RequestEspNowPairing(bool enable, CommandSource) override
  {
    ++pairing_calls;
    pairing_requested = enable;
    return CommandResult::OK;
  }

  void PublishNetStatus(const NetStatus& status) override { net = status; }
};

void TestHumanCliParsing()
{
  auto parse = [](const char* s)
  { return UsbConsoleProcessor::ParseLine(s, std::strlen(s)); };

  EXPECT_EQ(parse("   \r\n").kind, ParsedCmdKind::EMPTY);
  EXPECT_EQ(parse("help").kind, ParsedCmdKind::HELP);
  EXPECT_EQ(parse("STATUS").kind, ParsedCmdKind::STATUS);

  // Unified enabled semantics: on -> true, off -> false
  {
    const ParsedCommand on = parse("on");
    EXPECT_EQ(on.kind, ParsedCmdKind::OUTPUT_SET);
    EXPECT_TRUE(on.output_enabled);
    const ParsedCommand off = parse("OFF");
    EXPECT_EQ(off.kind, ParsedCmdKind::OUTPUT_SET);
    EXPECT_FALSE(off.output_enabled);
  }

  EXPECT_EQ(parse("clear").kind, ParsedCmdKind::CLEAR_FAULT);

  // Calibration parsing
  {
    const ParsedCommand c = parse("cal shunt 1.012 volt 0.998 coff -0.02");
    EXPECT_EQ(c.kind, ParsedCmdKind::CAL_SET);
    EXPECT_TRUE(c.has_shunt_gain);
    EXPECT_NEAR(c.shunt_gain, 1.012, 1e-5);
    EXPECT_TRUE(c.has_voltage_gain);
    EXPECT_NEAR(c.voltage_gain, 0.998, 1e-5);
    EXPECT_TRUE(c.has_current_offset);
    EXPECT_NEAR(c.current_offset_a, -0.02, 1e-5);

    EXPECT_EQ(parse("cal shunt abc").kind, ParsedCmdKind::INVALID);
    EXPECT_EQ(parse("cal shunt").kind, ParsedCmdKind::INVALID);
  }

  // Config parsing
  {
    const ParsedCommand c = parse("cfg ovp 28.5 ocp 15.0 mute on ch 6");
    EXPECT_EQ(c.kind, ParsedCmdKind::CFG_SET);
    EXPECT_TRUE(c.has_ovp);
    EXPECT_NEAR(c.ovp_v, 28.5, 1e-4);
    EXPECT_TRUE(c.has_ocp);
    EXPECT_NEAR(c.ocp_a, 15.0, 1e-4);
    EXPECT_TRUE(c.has_buzzer_muted);
    EXPECT_TRUE(c.buzzer_muted);
    EXPECT_TRUE(c.has_espnow_channel);
    EXPECT_EQ(c.espnow_channel, 6U);

    EXPECT_EQ(parse("cfg ch 15").kind, ParsedCmdKind::INVALID);
    EXPECT_EQ(parse("cfg reset_energy").kind, ParsedCmdKind::RESET_ENERGY);
  }

  // Stream / Bench / Wi-Fi
  {
    const ParsedCommand st = parse("stream json 100");
    EXPECT_EQ(st.kind, ParsedCmdKind::STREAM_SET);
    EXPECT_EQ(st.stream_mode, StreamMode::JSON);
    EXPECT_EQ(st.stream_interval_ms, 100U);

    const ParsedCommand b = parse("bench on");
    EXPECT_EQ(b.kind, ParsedCmdKind::BENCH_SET);
    EXPECT_FALSE(b.bench_toggle);
    EXPECT_TRUE(b.bench_enable);
    EXPECT_EQ(parse("bench status").kind, ParsedCmdKind::BENCH_STATUS);

    const ParsedCommand w = parse("wifi ap");
    EXPECT_EQ(w.kind, ParsedCmdKind::WIFI_SET);
    EXPECT_TRUE(w.wifi_enable);
    EXPECT_EQ(w.wifi_mode, WifiMode::AP);
  }

  // Oversized line rejected cleanly
  char huge[UsbConsoleProcessor::kMaxLineBytes + 2U];
  std::memset(huge, 'a', sizeof(huge) - 1U);
  huge[sizeof(huge) - 1U] = '\0';
  EXPECT_EQ(UsbConsoleProcessor::ParseLine(huge, sizeof(huge) - 1U).kind,
            ParsedCmdKind::INVALID);
}

void TestJsonLineParsingAndUnifiedSemantics()
{
  auto parse = [](const char* s)
  { return UsbConsoleProcessor::ParseLine(s, std::strlen(s)); };

  // Valid versioned output ON with request_id
  {
    const ParsedCommand c =
        parse("{\"v\":1,\"request_id\":42,\"cmd\":\"output\",\"enabled\":true}");
    EXPECT_EQ(c.protocol, ConsoleProtocolMode::JSON_LINE);
    EXPECT_EQ(c.kind, ParsedCmdKind::OUTPUT_SET);
    EXPECT_EQ(c.request_id, 42U);
    EXPECT_TRUE(c.output_enabled);
  }

  // Output OFF
  {
    const ParsedCommand c =
        parse("{\"v\":1,\"request_id\":43,\"cmd\":\"output\",\"enabled\":false}");
    EXPECT_EQ(c.kind, ParsedCmdKind::OUTPUT_SET);
    EXPECT_EQ(c.request_id, 43U);
    EXPECT_FALSE(c.output_enabled);
  }

  // Missing boolean enabled or wrong type rejected
  EXPECT_EQ(parse("{\"v\":1,\"request_id\":44,\"cmd\":\"output\",\"enabled\":1}").kind,
            ParsedCmdKind::INVALID);
  EXPECT_EQ(parse("{\"v\":1,\"request_id\":45,\"cmd\":\"output\"}").kind,
            ParsedCmdKind::INVALID);

  // Unsupported protocol version rejected
  EXPECT_EQ(parse("{\"v\":2,\"request_id\":46,\"cmd\":\"status\"}").kind,
            ParsedCmdKind::INVALID);

  // Malformed JSON rejected
  EXPECT_EQ(parse("{\"v\":1,\"cmd\":\"status\"").kind, ParsedCmdKind::INVALID);

  // Settings & calibrate JSON
  {
    const ParsedCommand c = parse(
        "{\"v\":1,\"request_id\":77,\"cmd\":\"settings\",\"ovp_v\":32.0,\"ocp_a\":18.0,"
        "\"buzzer_mute\":true,\"espnow_channel\":11}");
    EXPECT_EQ(c.kind, ParsedCmdKind::CFG_SET);
    EXPECT_EQ(c.request_id, 77U);
    EXPECT_NEAR(c.ovp_v, 32.0, 1e-4);
    EXPECT_NEAR(c.ocp_a, 18.0, 1e-4);
    EXPECT_TRUE(c.buzzer_muted);
    EXPECT_EQ(c.espnow_channel, 11U);
  }
}

void TestStreamAt20Ms()
{
  MockFacade facade;
  UsbConsoleProcessor proc;
  char out[UsbConsoleProcessor::kMaxResponseBytes] = {};
  facade.settings.rotation = DisplayRotation::DEG_270;
  const char* commands[] = {
      "stream json 20",
      "stream json 5",
      R"({"v":1,"cmd":"stream","mode":"json","interval_ms":20})",
      R"({"v":1,"cmd":"stream","mode":"json","interval_ms":5})",
  };
  for (const char* command : commands)
  {
    const auto parsed = UsbConsoleProcessor::ParseLine(command, std::strlen(command));
    EXPECT_EQ(parsed.kind, ParsedCmdKind::STREAM_SET);
    EXPECT_EQ(parsed.stream_mode, StreamMode::JSON);
    EXPECT_EQ(parsed.stream_interval_ms, 20U);
    EXPECT_TRUE(
        proc.ProcessLine(command, std::strlen(command), facade, out, sizeof(out)) > 0U);
    EXPECT_EQ(proc.GetStreamMode(), StreamMode::JSON);
    EXPECT_EQ(proc.GetStreamIntervalMs(), 20U);
    for (unsigned i = 0U; i < 2U; ++i)
    {
      facade.now_ms += 19U;
      EXPECT_EQ(proc.PollStream(facade, out, sizeof(out)), 0U);
      ++facade.now_ms;
      const size_t n = proc.PollStream(facade, out, sizeof(out));
      EXPECT_TRUE(n > 0U);
      EXPECT_EQ(n, std::strlen(out));
      EXPECT_TRUE(std::strstr(out, "\"request_id\":0,") != nullptr);
      EXPECT_TRUE(std::strstr(out, "\"rotation\":270}\n") != nullptr);
      EXPECT_EQ(proc.PollStream(facade, out, sizeof(out)), 0U);
    }
  }
}

void TestStatusJson()
{
  PowerSnapshot snap{};
  NetStatus net{};
  snap.board_variant = BoardVariant::PRO_INA228;
  snap.state = PowerState::FAULT_LATCHED;
  snap.enable_epoch = 123U;
  snap.last_control_source = CommandSource::USB_CONSOLE;
  snap.now_ms = 1000U;
  snap.sample_age_ms = 10U;
  snap.sample.valid = true;
  snap.sample.timestamp_ms = 990U;
  snap.sample.seq = 42U;
  snap.sample.bus_voltage_v = 12.5f;
  snap.sample.current_a = -1.25f;
  snap.sample.power_w = -15.625f;
  snap.sample.die_temp_c = 37.25f;
  snap.sample.has_die_temp = true;
  snap.energy.mah = 1.5;
  snap.energy.mwh = 18.75;
  snap.energy.effective_sample_hz = 99.5f;
  snap.energy.peak_voltage_v = 13.25f;
  snap.energy.peak_current_a = 3.5f;
  snap.energy.peak_power_w = 43.75f;
  snap.fault.code = FaultCode::OVER_CURRENT;
  snap.fault.trigger_value = 3.25f;
  snap.fault.threshold_value = 3.0f;
  snap.fault.condition_cleared = false;
  snap.buzzer_muted = true;
  net.remote.paired = true;
  net.remote.last_rssi = -65;
  net.remote.peer_mac[0] = 0xAB;
  net.remote.session_id = 444;
  net.remote.mode = RemoteMode::PORTABLE_BUTTON;
  net.remote.pairing_active = true;
  std::strcpy(net.ssid, "a\"b\\c");
  snap.sensor_online = true;
  snap.sample.source = SensorType::INA228;
  snap.sample.shunt_voltage_v = 0.001234f;
  snap.energy.active_runtime_ms = 111;
  snap.energy.poll_hz = 50;
  snap.energy.valid_samples = 33;
  snap.on_duration_ms = 84;
  snap.remote_lease_active = true;
  snap.remote_lease_remaining_ms = 112;
  snap.fault.local_confirmed = true;

  constexpr char expected[] =
      "{\"v\":1,\"request_id\":7,\"ok\":true,\"board\":\"pro\","
      "\"output_enabled\":false,\"state\":\"FAULT_LATCHED\",\"fault\":\"OVER_CURRENT\","
      "\"fault_code\":1,\"enable_epoch\":123,\"source\":\"usb_console\",\"valid\":true,"
      "\"v_v\":12.5000,\"i_a\":-1.2500,\"p_w\":-15.625,\"mah\":1.500,\"mwh\":18.750,"
      "\"age_ms\":10,\"hz\":99.5,\"wifi\":\"off\",\"ip\":\"0.0.0.0\","
      "\"ts_ms\":990,\"seq\":42,"
      "\"die_temp_c\":37.25,\"has_die_temp\":true,"
      "\"peak_v\":13.2500,\"peak_i\":3.5000,\"peak_p\":43.750,"
      "\"fault_peak\":3.250,\"fault_threshold\":3.000,\"condition_cleared\":false,"
      "\"buzzer_muted\":true,\"local_confirmed\":true,\"remote_lease_active\":true,"
      "\"remote_lease_remaining_ms\":112,\"remote_paired\":true,\"remote_linked\":false,"
      "\"remote_mode\":\"portable\",\"remote_mac\":\"AB:00:00:00:00:00\","
      "\"remote_rssi\":-65,\"remote_session_id\":444,\"pairing_active\":true,"
      "\"channel\":1,\"mac\":\"00:00:00:00:00:00\",\"ssid\":\"a\\\"b\\\\c\","
      "\"rssi\":0,\"sta_clients\":0,\"ap_running\":false,\"http_running\":false,"
      "\"espnow_ready\":false,\"monitor\":{\"running\":false,\"samples\":0,\"session\":0,"
      "\"capacity\":13430,\"full\":false,\"interrupted\":false,\"storage_error\":false,"
      "\"power\":{\"limit\":null,\"peak\":0,\"count\":0,\"above\":false,\"over_samples\":"
      "0,\"over_ms\":0},"
      "\"voltage\":{\"limit\":null,\"peak\":0,\"count\":0,\"above\":false,\"over_"
      "samples\":0,\"over_ms\":0},"
      "\"current\":{\"limit\":null,\"peak\":0,\"count\":0,\"above\":false,\"over_"
      "samples\":0,\"over_ms\":0}},"
      "\"sensor\":\"INA228\",\"sensor_online\":true,"
      "\"shunt_v\":0.001234,\"on_duration_ms\":84,\"active_runtime_ms\":111,"
      "\"poll_hz\":50.0,\"valid_samples\":33,\"rotation\":90}\n";
  char out[UsbConsoleProcessor::kMaxResponseBytes] = {};
  const size_t n = UsbConsoleProcessor::FormatStatusJson(snap, net, 7U, out, sizeof(out));
  EXPECT_EQ(n, sizeof(expected) - 1U);
  EXPECT_TRUE(n < UsbConsoleProcessor::kMaxResponseBytes);
  EXPECT_EQ(std::strcmp(out, expected), 0);
  snap.sample.valid = false;
  EXPECT_TRUE(UsbConsoleProcessor::FormatStatusJson(snap, net, 7U, out, sizeof(out)) >
              0U);
  EXPECT_TRUE(std::strstr(out, "\"ts_ms\":1000,") != nullptr);
}

void TestMonitorHistory()
{
  MockFacade f;
  f.snap.monitor.session = 7;
  f.snap.monitor.voltage.count = 101;
  f.snap.monitor.voltage.above = true;
  char buf[UsbConsoleProcessor::kMaxResponseBytes]{};
  UsbConsoleProcessor proc;
  const char cmd[] =
      R"({"cmd":"monitor_history","channel":"voltage","session":7,"request_id":2})";
  auto n = proc.ProcessLine(cmd, sizeof(cmd) - 1, f, buf, sizeof(buf));
  EXPECT_TRUE(n > 0 && n < sizeof(buf));
  EXPECT_TRUE(std::strstr(buf, R"("total":100)") != nullptr);
  unsigned tuples = 0;
  for (size_t i = 0; i < n; ++i)
    if (buf[i] == '[') ++tuples;
  EXPECT_EQ(tuples, MONITOR_HISTORY_SIZE + 1);
  const char page[] = R"({"channel":"voltage","session":7,"paged":true,"since":0})";
  n = FormatMonitorHistory(f, page, sizeof(page) - 1, 9, buf, sizeof(buf));
  EXPECT_TRUE(n > 0 && n < sizeof(buf));
  EXPECT_TRUE(std::strstr(buf, R"("total":100,"next":40)") != nullptr);
  const char tail[] = R"({"channel":"voltage","session":7,"paged":true,"since":80})";
  n = FormatMonitorHistory(f, tail, sizeof(tail) - 1, 9, buf, sizeof(buf));
  EXPECT_TRUE(n > 0 && std::strstr(buf, R"("next":100)") != nullptr);
  const char stale[] = R"({"channel":"voltage","session":6})";
  EXPECT_EQ(FormatMonitorHistory(f, stale, sizeof(stale) - 1, 0, buf, sizeof(buf)), 0U);
  std::strcpy(buf, R"({"channel":"voltage","session":7,"since":100})");
  EXPECT_TRUE(FormatMonitorHistory(f, buf, std::strlen(buf), 0, buf, sizeof(buf)) > 0);
  EXPECT_TRUE(std::strstr(buf, R"("events":[])") != nullptr);
}

void TestStatusJsonLimits()
{
  PowerSnapshot snap{};
  NetStatus net{};
  std::strcpy(net.ip, "255.255.255.255");
  snap.board_variant = BoardVariant::UNKNOWN;
  snap.last_control_source = CommandSource::ESPNOW_REMOTE;
  snap.fault.code = FaultCode::REMOTE_LEASE_TIMEOUT;
  snap.fault.condition_cleared = false;
  snap.enable_epoch = snap.sample_age_ms = snap.now_ms = snap.sample.seq = UINT32_MAX;
  constexpr float low = std::numeric_limits<float>::lowest();
  snap.sample.bus_voltage_v = snap.sample.current_a = snap.sample.power_w = low;
  snap.sample.die_temp_c = snap.energy.effective_sample_hz = low;
  snap.energy.peak_voltage_v = snap.energy.peak_current_a = snap.energy.peak_power_w =
      low;
  snap.fault.trigger_value = snap.fault.threshold_value = low;
  snap.energy.mah = snap.energy.mwh = std::numeric_limits<double>::lowest();
  char out[UsbConsoleProcessor::kMaxResponseBytes] = {};
  const size_t n =
      UsbConsoleProcessor::FormatStatusJson(snap, net, UINT32_MAX, out, sizeof(out));
  EXPECT_TRUE(n >= 2U && n < UsbConsoleProcessor::kMaxResponseBytes);
  EXPECT_EQ(n, std::strlen(out));
  EXPECT_TRUE(n >= 2U && std::strcmp(out + n - 2U, "}\n") == 0);
  EXPECT_TRUE(std::strstr(out, "\"ts_ms\":4294967295,\"seq\":4294967295,") != nullptr);
  const char* mah = std::strstr(out, "\"mah\":");
  EXPECT_TRUE(mah != nullptr && std::strtod(mah + 6, nullptr) == snap.energy.mah);
  float peak_v = 0.0f;
  EXPECT_TRUE(json::ExtractFloat(out, n, "peak_v", peak_v));
  EXPECT_EQ(peak_v, low);
  EXPECT_TRUE(std::strstr(out, "\"condition_cleared\":false,\"buzzer_muted\":false,") !=
              nullptr);
  EXPECT_EQ(UsbConsoleProcessor::FormatStatusJson(snap, net, UINT32_MAX, out, n), 0U);

  snap.sample.die_temp_c = std::numeric_limits<float>::quiet_NaN();
  snap.energy.mah = std::numeric_limits<double>::infinity();
  EXPECT_TRUE(UsbConsoleProcessor::FormatStatusJson(snap, net, 0U, out, sizeof(out)) >
              0U);
  EXPECT_TRUE(std::strstr(out, "\"die_temp_c\":null,") != nullptr);
  EXPECT_TRUE(std::strstr(out, "\"mah\":null,") != nullptr);
}

void TestConfigAndDisplay()
{
  MockFacade f;
  UsbConsoleProcessor proc;
  char out[UsbConsoleProcessor::kMaxResponseBytes] = {};
  const auto run = [&](const char* line)
  {
    const auto n = proc.ProcessLine(line, std::strlen(line), f, out, sizeof(out));
    EXPECT_TRUE(n > 0 && n == std::strlen(out) && out[n - 1] == '\n');
    EXPECT_TRUE(std::strstr(out, "privateAP") == nullptr);
    EXPECT_TRUE(std::strstr(out, "privateSTA") == nullptr);
    EXPECT_TRUE(std::strstr(out, "\"ap_pass\"") == nullptr);
    EXPECT_TRUE(std::strstr(out, "\"sta_pass\"") == nullptr);
  };
  const auto contains = [&](const char* item)
  { return std::strstr(out, item) != nullptr; };
  run("bench rotate");
  EXPECT_EQ(f.settings.rotation, DisplayRotation::DEG_270);
  EXPECT_EQ(f.last_ui_event.type, UiEventType::NONE);
  run(R"({"cmd":"diagnostics","request_id":99})");
  EXPECT_TRUE(contains("\"request_id\":99,\"ok\":true,\"uptime_ms\":1000"));
  EXPECT_TRUE(contains("\"fps\":31.5"));
  EXPECT_TRUE(contains("\"rotation\":270"));
  run(R"({"cmd":"status"})");
  EXPECT_TRUE(contains("\"rotation\":270"));
  run(R"({"cmd":"display","action":"rotate"})");
  EXPECT_EQ(f.settings.rotation, DisplayRotation::DEG_90);
  EXPECT_EQ(f.last_ui_event.type, UiEventType::NONE);
  run(R"({"cmd":"display","action":"diag_on"})");
  EXPECT_EQ(f.last_ui_event.type, UiEventType::ENTER_DIAGNOSTIC);
  run(R"({"cmd":"display","action":"unknown"})");
  EXPECT_TRUE(contains("INVALID_ARG"));
  run(R"({"cmd":"help"})");
  EXPECT_TRUE(contains("diagnostics") && contains("display"));
  run("help");
  EXPECT_TRUE(contains("rotate") && contains("forget"));

  run("wifi cfg ap lab privateAP");
  EXPECT_EQ(std::strcmp(f.settings.wifi_ap_pass, "privateAP"), 0);
  EXPECT_EQ(f.wifi_calls, 0);
  run(R"({"cmd":"wifi","enabled":true,"mode":"ap"})");
  EXPECT_EQ(f.wifi_requested_mode, WifiMode::AP);
  EXPECT_EQ(f.wifi_calls, 1);
  run(R"({"cmd":"wifi","ap_ssid":"abc\"\\\t"})");
  EXPECT_EQ(f.wifi_calls, 2);
  EXPECT_EQ(std::strcmp(f.settings.wifi_ap_ssid, "abc\"\\\t"), 0);
  EXPECT_EQ(std::strcmp(f.settings.wifi_ap_pass, "privateAP"), 0);
  run("wifi cfg sta test privateSTA");
  EXPECT_EQ(f.wifi_calls, 2);
  EXPECT_EQ(std::strcmp(f.settings.wifi_sta_ssid, "test"), 0);
  run(R"({"cmd":"wifi","mode":"sta"})");
  EXPECT_EQ(f.settings.wifi_mode, WifiMode::STA);
  EXPECT_EQ(f.wifi_requested_mode, WifiMode::STA);
  EXPECT_EQ(f.wifi_calls, 3);
  run(R"({"cmd":"settings","rotation":270,"sta_ssid":"hot\nspot","sta_pass":"privateSTA"})");
  EXPECT_EQ(f.settings.rotation, DisplayRotation::DEG_270);
  EXPECT_EQ(f.wifi_calls, 4);
  std::strcpy(f.net.ssid, "current\"net");
  run(R"({"cmd":"wifi"})");
  EXPECT_TRUE(contains(R"("ssid":"current\"net")"));
  EXPECT_TRUE(contains(R"("ap_ssid":"abc\"\\\t")"));
  EXPECT_TRUE(contains(R"("sta_ssid":"hot\nspot")"));
  EXPECT_TRUE(contains("\"has_sta_pass\":true") && contains("\"has_ap_pass\":true"));
  const char* keys[] = {"wifi_enabled",
                        "mode",
                        "ip",
                        "mac",
                        "channel",
                        "rssi",
                        "sta_clients",
                        "ap_running",
                        "http_running",
                        "espnow_ready",
                        "remote_paired",
                        "remote_linked",
                        "pairing_active",
                        "remote_mode",
                        "remote_mac",
                        "remote_rssi",
                        "remote_session_id"};
  for (auto key : keys) EXPECT_TRUE(json::HasField(out, std::strlen(out), key));
  run(R"({"cmd":"settings"})");
  EXPECT_TRUE(contains("\"rotation\":270") && contains("\"wifi_mode\":\"sta\""));
  EXPECT_TRUE(contains(R"("ap_ssid":"abc\"\\\t")"));
  EXPECT_TRUE(contains(R"("sta_ssid":"hot\nspot")"));
  const char* fields[] = {"has_ap_pass",
                          "has_sta_pass",
                          "remote_estop_lease_required",
                          "otp_ext_c",
                          "ocp_debounce_ms",
                          "ovp_debounce_ms",
                          "uvp_debounce_ms",
                          "sensor_stale_timeout_ms",
                          "enable_min_interval_ms"};
  for (auto key : fields) EXPECT_TRUE(json::HasField(out, std::strlen(out), key));

  const auto before = f.settings_calls;
  const char* bad[] = {
      R"({"cmd":"settings","rotation":180})",
      R"({"cmd":"settings","rotation":"90"})",
      R"({"cmd":"wifi","mode":"invalid"})",
      R"({"cmd":"wifi","ap_ssid":""})",
      R"({"cmd":"wifi","enabled":true,"ap_pass":"short"})",
      R"({"cmd":"settings","sta_ssid":"123456789012345678901234567890123","rotation":90})",
      R"({"cmd":"settings","sta_pass":false})",
      R"({"cmd":"wifi","enabled":0})",
      R"({"cmd":"wifi","sta_pass":"12345678901234567890123456789012345678901234567890123456789012345"})"};
  for (auto line : bad)
  {
    run(line);
    EXPECT_TRUE(contains("INVALID_ARG"));
  }
  run("wifi cfg sta lab short");
  EXPECT_TRUE(contains("ERR"));
  EXPECT_EQ(f.settings_calls, before);
  EXPECT_EQ(f.wifi_calls, 4);
  run(R"({"cmd":"settings","wifi_mode":"ap","ap_pass":""})");
  EXPECT_EQ(f.wifi_requested_mode, WifiMode::AP);
  EXPECT_EQ(f.settings.wifi_ap_pass[0], '\0');
  run(R"({"cmd":"settings","wifi_mode":"off"})");
  EXPECT_FALSE(f.wifi_requested);
  EXPECT_EQ(f.wifi_requested_mode, WifiMode::OFF);
  EXPECT_EQ(f.wifi_calls, 6);
  run("wifi cfg sta open");
  EXPECT_EQ(f.settings.wifi_sta_pass[0], '\0');
  EXPECT_EQ(f.wifi_calls, 6);
  f.settings_result = CommandResult::REJECTED_FORBIDDEN;
  run(R"({"cmd":"wifi","mode":"ap"})");
  EXPECT_TRUE(contains("FORBIDDEN"));
  EXPECT_EQ(f.wifi_calls, 6);
  f.settings_result = CommandResult::REJECTED_STORAGE_ERR;
  run(R"({"cmd":"wifi","mode":"ap"})");
  EXPECT_TRUE(contains("STORAGE_ERR"));
  EXPECT_EQ(f.wifi_calls, 7);
  f.settings_result = CommandResult::OK;
  run("wifi sta");
  EXPECT_EQ(f.settings.ActiveWifiMode(), WifiMode::STA);
  run("wifi off");
  EXPECT_EQ(f.settings.ActiveWifiMode(), WifiMode::OFF);
  EXPECT_EQ(f.settings.wifi_mode, WifiMode::STA);
  EXPECT_EQ(f.ToggleLocalWifi(), CommandResult::OK);
  EXPECT_EQ(f.settings.ActiveWifiMode(), WifiMode::STA);
  EXPECT_EQ(f.wifi_requested_mode, WifiMode::STA);
  EXPECT_EQ(f.ToggleLocalWifi(), CommandResult::OK);
  EXPECT_FALSE(f.wifi_requested);
  EXPECT_EQ(f.settings.wifi_mode, WifiMode::STA);
  run(R"({"cmd":"wifi","enabled":true})");
  EXPECT_EQ(f.settings.ActiveWifiMode(), WifiMode::STA);
  EXPECT_EQ(f.wifi_requested_mode, WifiMode::STA);
  run(R"({"cmd":"pair","enabled":true})");
  EXPECT_TRUE(f.pairing_requested);
  f.settings.espnow_paired = true;
  run(R"({"cmd":"pair","enabled":true,"clear_peer":true})");
  EXPECT_FALSE(f.pairing_requested);
  EXPECT_FALSE(f.settings.espnow_paired);
  f.settings.espnow_paired = true;
  run("wifi forget");
  EXPECT_FALSE(f.settings.espnow_paired);
  EXPECT_EQ(f.pairing_calls, 3);
}

void TestProcessLineExecutionAndRateLimiter()
{
  MockFacade facade;
  facade.snap.board_variant = BoardVariant::NORMAL_INA226;
  facade.snap.state = PowerState::OFF;
  facade.snap.enable_epoch = 5U;

  UsbConsoleProcessor proc;
  char out[UsbConsoleProcessor::kMaxResponseBytes] = {};

  const char* query = "bench status";
  (void)proc.ProcessLine(query, std::strlen(query), facade, out, sizeof(out));
  EXPECT_TRUE(std::strstr(out, "ready=1 mode=1 page=4 fps=31.5") != nullptr);
  EXPECT_TRUE(std::strstr(out, "frames=80 errors=1 last_error=-12 failed_y=16") !=
              nullptr);
  EXPECT_EQ(facade.last_ui_event.type, UiEventType::NONE);
  (void)proc.ProcessLine("bench prev", 10, facade, out, sizeof(out));
  EXPECT_EQ(facade.last_ui_event.type, UiEventType::PAGE_PREV);
  (void)proc.ProcessLine("bench next", 10, facade, out, sizeof(out));
  EXPECT_EQ(facade.last_ui_event.type, UiEventType::PAGE_NEXT);
  EXPECT_EQ(facade.last_ui_event.source, CommandSource::USB_CONSOLE);
  (void)proc.ProcessLine("bench lcd", 9, facade, out, sizeof(out));
  EXPECT_EQ(facade.last_ui_event.type, UiEventType::REINIT_DISPLAY);
  (void)proc.ProcessLine("bench beep", 10, facade, out, sizeof(out));
  EXPECT_EQ(facade.last_alarm.type, AlarmEventType::KEY_CLICK);
  EXPECT_EQ(facade.last_ui_event.type, UiEventType::REINIT_DISPLAY);
  EXPECT_FALSE(facade.snap.output_enabled);

  // JSON output ON forwards enabled=true and expected_epoch=5
  const char* req_on = "{\"v\":1,\"request_id\":101,\"cmd\":\"output\",\"enabled\":true}";
  const size_t n1 =
      proc.ProcessLine(req_on, std::strlen(req_on), facade, out, sizeof(out));
  EXPECT_TRUE(n1 > 0U);
  EXPECT_EQ(facade.last_cmd.type, CommandType::SET_OUTPUT);
  EXPECT_TRUE(facade.last_cmd.enabled);
  EXPECT_EQ(facade.last_cmd.expected_epoch, 5U);
  EXPECT_TRUE(std::strstr(out, "\"request_id\":101") != nullptr);
  EXPECT_TRUE(std::strstr(out, "\"output_enabled\":true") != nullptr);

  // JSON output OFF invokes unconditional RequestEmergencyOff first!
  const char* req_off =
      "{\"v\":1,\"request_id\":102,\"cmd\":\"output\",\"enabled\":false}";
  const size_t n2 =
      proc.ProcessLine(req_off, std::strlen(req_off), facade, out, sizeof(out));
  EXPECT_TRUE(n2 > 0U);
  EXPECT_EQ(facade.estop_calls, 1);
  EXPECT_FALSE(facade.last_cmd.enabled);
  EXPECT_TRUE(std::strstr(out, "\"output_enabled\":false") != nullptr);

  // Invalid calibration gain=0 rejected before touching facade
  const char* bad_cal =
      "{\"v\":1,\"request_id\":103,\"cmd\":\"calibrate\",\"shunt_gain\":0}";
  (void)proc.ProcessLine(bad_cal, std::strlen(bad_cal), facade, out, sizeof(out));
  EXPECT_TRUE(std::strstr(out, "\"ok\":false") != nullptr);
  EXPECT_NEAR(facade.settings.calibration.shunt_gain, 1.0, 1e-6);

  // TxRateLimiter enforces burst & refill
  TxRateLimiter lim(1000U, 200U);
  EXPECT_TRUE(lim.TryConsume(0U, 150U));
  EXPECT_FALSE(lim.TryConsume(0U, 100U));   // only 50 left
  EXPECT_TRUE(lim.TryConsume(100U, 100U));  // +100 refilled -> 150 available
}

}  // namespace

int main()
{
  RUN_TEST(TestHumanCliParsing);
  RUN_TEST(TestJsonLineParsingAndUnifiedSemantics);
  RUN_TEST(TestStreamAt20Ms);
  RUN_TEST(TestStatusJson);
  RUN_TEST(TestMonitorHistory);
  RUN_TEST(TestStatusJsonLimits);
  RUN_TEST(TestConfigAndDisplay);
  RUN_TEST(TestProcessLineExecutionAndRateLimiter);
  return test_harness::Finish("usb_console");
}
