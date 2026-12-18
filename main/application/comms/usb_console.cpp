#include "comms/usb_console.hpp"

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "comms/net_service.hpp"

namespace power_meter::comms
{

namespace json
{
bool DecodeUnicodeEscape(const char*& p, const char* stop, char* out, size_t cap,
                         size_t& used) noexcept
{
  const auto read_unit = [&](uint32_t& value)
  {
    if (stop - p < 5) return false;
    value = 0;
    for (int i = 0; i < 4; ++i)
    {
      const char c = *++p;
      value *= 16U;
      if (c >= '0' && c <= '9')
        value += c - '0';
      else if (c >= 'A' && c <= 'F')
        value += c - 'A' + 10;
      else if (c >= 'a' && c <= 'f')
        value += c - 'a' + 10;
      else
        return false;
    }
    return true;
  };
  uint32_t code = 0;
  // Embedded NUL would silently shorten a credential passed to the Wi-Fi driver.
  if (!read_unit(code) || !code) return false;
  if (code >= 0xD800U && code <= 0xDFFFU)
  {
    if (code >= 0xDC00U || stop - p < 7 || p[1] != '\\' || p[2] != 'u') return false;
    p += 2;
    uint32_t low = 0;
    if (!read_unit(low) || low < 0xDC00U || low > 0xDFFFU) return false;
    code = 0x10000U + ((code - 0xD800U) << 10U) + (low - 0xDC00U);
  }
  // SSID and password limits are in UTF-8 bytes, including escaped input.
  const size_t bytes = code <= 0x7FU     ? 1U
                       : code <= 0x7FFU  ? 2U
                       : code <= 0xFFFFU ? 3U
                                         : 4U;
  if (used >= cap || bytes >= cap - used) return false;
  for (size_t i = bytes - 1; i > 0; --i)
  {
    out[used + i] = static_cast<char>(0x80U | (code & 63U));
    code >>= 6U;
  }
  constexpr unsigned prefixes[] = {0, 0, 0xC0, 0xE0, 0xF0};
  out[used] = static_cast<char>(prefixes[bytes] | code);
  used += bytes;
  return true;
}

size_t EscapeString(const char* src, char* dst, size_t dst_cap) noexcept
{
  if (!dst || !dst_cap) return 0U;
  size_t used = 0;
  constexpr char hex[] = "0123456789ABCDEF";
  while (src && *src)
  {
    const unsigned char c = static_cast<unsigned char>(*src++);
    char escaped[6] = {'\\'};
    size_t count = 2;
    switch (c)
    {
      case '"':
      case '\\':
        escaped[1] = static_cast<char>(c);
        break;
      case '\b':
        escaped[1] = 'b';
        break;
      case '\f':
        escaped[1] = 'f';
        break;
      case '\n':
        escaped[1] = 'n';
        break;
      case '\r':
        escaped[1] = 'r';
        break;
      case '\t':
        escaped[1] = 't';
        break;
      default:
        if (c < 0x20)
        {
          escaped[1] = 'u';
          escaped[2] = escaped[3] = '0';
          escaped[4] = hex[c >> 4];
          escaped[5] = hex[c & 15];
          count = 6;
        }
        else
        {
          escaped[0] = static_cast<char>(c);
          count = 1;
        }
    }
    if (count >= dst_cap - used) break;
    std::memcpy(dst + used, escaped, count);
    used += count;
  }
  dst[used] = '\0';
  return used;
}

void FormatMacString(const uint8_t mac[6], char out[18]) noexcept
{
  std::snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
                mac[4], mac[5]);
}

bool ValidateWifiCredentials(const char* ssid, bool allow_empty_ssid,
                             const char* pass) noexcept
{
  if (!ssid || (!allow_empty_ssid && !*ssid) || std::strlen(ssid) > 32U) return false;
  const size_t n = pass ? std::strlen(pass) : 0U;
  return n == 0U || (n >= 8U && n <= 64U);
}

void Writer::Append(const char* format, ...) noexcept
{
  if (!cap_) return;
  va_list args;
  va_start(args, format);
  const int n = std::vsnprintf(out_ + used_, cap_ - used_, format, args);
  va_end(args);
  if (n <= 0 || static_cast<size_t>(n) >= cap_ - used_)
  {
    out_[0] = '\0';
    cap_ = 0U;
    return;
  }
  used_ += static_cast<size_t>(n);
}

void Writer::AppendMonitor(const MonitorSession& m) noexcept
{
  Append(",\"monitor\":{\"running\":%s,\"samples\":%u,\"session\":%u", Bool(m.running),
         static_cast<unsigned>(m.samples), static_cast<unsigned>(m.session));
  Append(",\"capacity\":%u,\"full\":%s,\"interrupted\":%s,\"storage_error\":%s",
         static_cast<unsigned>(MONITOR_CAPACITY), Bool(m.full), Bool(m.interrupted),
         Bool(m.storage_error));
  const auto channel = [&](const char* name, float limit, const MonitorChannel& c)
  {
    Append(",\"%s\":{\"limit\":", name);
    if (limit < 0.f)
      Append("null");
    else
      Append("%.9g", static_cast<double>(limit));
    Append(",\"peak\":%.9g,\"count\":%u,\"above\":%s,\"over_samples\":%u,\"over_ms\":%u",
           static_cast<double>(c.peak), static_cast<unsigned>(c.count), Bool(c.above),
           static_cast<unsigned>(c.over_samples), static_cast<unsigned>(c.over_ms));
    if (c.above)
      Append(",\"active\":[%u,%u,%.9g,%u]", static_cast<unsigned>(c.active.start_ms),
             static_cast<unsigned>(c.active.duration_ms),
             static_cast<double>(c.active.peak), static_cast<unsigned>(c.active.points));
    Append("}");
  };
  channel("power", m.limits.power, m.power);
  channel("voltage", m.limits.voltage, m.voltage);
  channel("current", m.limits.current, m.current);
  Append("}");
}

void Writer::AppendNetwork(const NetStatus& net) noexcept
{
  char peer[18], mac[103], ssid[193];
  FormatMacString(net.remote.peer_mac, peer);
  EscapeString(net.mac, mac, sizeof(mac));
  EscapeString(net.ssid, ssid, sizeof(ssid));
  Append(
      "\"remote_paired\":%s,\"remote_linked\":%s,\"remote_mode\":\"%s\","
      "\"remote_mac\":\"%s\",\"remote_rssi\":%d,\"remote_session_id\":%u,"
      "\"pairing_active\":%s,\"channel\":%u,\"mac\":\"%s\",\"ssid\":\"%s\","
      "\"rssi\":%d,\"sta_clients\":%u,\"ap_running\":%s,\"http_running\":%s,\"espnow_"
      "ready\":%s",
      Bool(net.remote.paired), Bool(net.remote.link_alive), ToString(net.remote.mode),
      peer, net.remote.last_rssi, static_cast<unsigned>(net.remote.session_id),
      Bool(net.remote.pairing_active), static_cast<unsigned>(net.channel), mac, ssid,
      net.rssi, static_cast<unsigned>(net.sta_clients), Bool(net.ap_running),
      Bool(net.http_running), Bool(net.espnow_ready));
}

void Writer::AppendCredentials(const SettingsData& s) noexcept
{
  char ssid[193];
  EscapeString(s.wifi_ap_ssid, ssid, sizeof(ssid));
  Append("\"ap_ssid\":\"%s\",\"has_ap_pass\":%s,", ssid, Bool(s.wifi_ap_pass[0]));
  EscapeString(s.wifi_sta_ssid, ssid, sizeof(ssid));
  Append("\"sta_ssid\":\"%s\",\"has_sta_pass\":%s", ssid, Bool(s.wifi_sta_pass[0]));
}

void Writer::AppendSettings(const SettingsData& s) noexcept
{
  const auto& p = s.protection;
  Append(
      "\"ovp_v\":%.3f,\"uvp_v\":%.3f,\"uvp_enabled\":%s,\"ocp_a\":%.3f,"
      "\"otp_c\":%.2f,\"remote_lease_ms\":%u,\"buzzer_mute\":%s,"
      "\"allow_remote_enable\":%s,\"allow_remote_fault_clear\":%s,"
      "\"remote_estop_lease_required\":%s,\"wifi_mode\":\"%s\",\"espnow_channel\":%u,"
      "\"rotation\":%u,\"otp_ext_c\":%.2f,\"ocp_debounce_ms\":%u,\"ovp_debounce_ms\":%u,"
      "\"uvp_debounce_ms\":%u,\"sensor_stale_timeout_ms\":%u,\"enable_min_interval_ms\":%"
      "u,",
      static_cast<double>(p.ovp_limit_v), static_cast<double>(p.uvp_limit_v),
      Bool(p.uvp_enabled), static_cast<double>(p.ocp_limit_a),
      static_cast<double>(p.otp_die_limit_c),
      static_cast<unsigned>(p.remote_lease_timeout_ms), Bool(s.buzzer_muted),
      Bool(s.allow_remote_enable), Bool(s.allow_remote_fault_clear),
      Bool(s.remote_estop_lease_required), ToString(s.wifi_mode),
      static_cast<unsigned>(s.espnow_channel),
      static_cast<unsigned>(RotationDegrees(s.rotation)),
      static_cast<double>(p.otp_ext_limit_c), static_cast<unsigned>(p.ocp_debounce_ms),
      static_cast<unsigned>(p.ovp_debounce_ms), static_cast<unsigned>(p.uvp_debounce_ms),
      static_cast<unsigned>(p.sensor_stale_timeout_ms),
      static_cast<unsigned>(p.enable_min_interval_ms));
  AppendCredentials(s);
}
}  // namespace json

using json::StatusNumber;

namespace
{

bool EqualsIgnoreCase(const char* a, const char* b) noexcept
{
  if (a == nullptr || b == nullptr)
  {
    return false;
  }
  while (*a != '\0' && *b != '\0')
  {
    if (std::tolower(static_cast<unsigned char>(*a)) !=
        std::tolower(static_cast<unsigned char>(*b)))
    {
      return false;
    }
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

bool ParseStrictFloat(const char* str, float& out) noexcept
{
  if (str == nullptr || *str == '\0')
  {
    return false;
  }
  char* endptr = nullptr;
  const float val = std::strtof(str, &endptr);
  if (endptr == str || *endptr != '\0' || !std::isfinite(val))
  {
    return false;
  }
  out = val;
  return true;
}

bool ParseStrictUint32(const char* str, uint32_t& out) noexcept
{
  if (str == nullptr || *str == '\0' || *str == '-' || *str == '+')
  {
    return false;
  }
  uint64_t acc = 0U;
  for (const char* p = str; *p != '\0'; ++p)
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

bool ParseBoolToken(const char* str, bool& out) noexcept
{
  if (EqualsIgnoreCase(str, "1") || EqualsIgnoreCase(str, "true") ||
      EqualsIgnoreCase(str, "on") || EqualsIgnoreCase(str, "yes"))
  {
    out = true;
    return true;
  }
  if (EqualsIgnoreCase(str, "0") || EqualsIgnoreCase(str, "false") ||
      EqualsIgnoreCase(str, "off") || EqualsIgnoreCase(str, "no"))
  {
    out = false;
    return true;
  }
  return false;
}

void SetError(ParsedCommand& cmd, const char* msg) noexcept
{
  cmd.kind = ParsedCmdKind::INVALID;
  std::snprintf(cmd.error_msg, sizeof(cmd.error_msg), "%s", msg);
}

size_t SafeSnprintfLen(int n, size_t cap) noexcept
{
  if (n <= 0 || cap == 0U)
  {
    return 0U;
  }
  const size_t un = static_cast<size_t>(n);
  return (un >= cap) ? 0U : un;
}

size_t FormatResultJson(uint32_t request_id, CommandResult res, const PowerSnapshot& snap,
                        const char* err_msg, char* out_buf, size_t out_cap) noexcept
{
  if (out_buf == nullptr || out_cap == 0U)
  {
    return 0U;
  }
  const bool ok = (res == CommandResult::OK);
  const int n = std::snprintf(
      out_buf, out_cap,
      "{\"v\":%u,\"request_id\":%u,\"ok\":%s,\"result\":\"%s\","
      "\"output_enabled\":%s,\"state\":\"%s\",\"fault\":\"%s\","
      "\"enable_epoch\":%u,\"error\":\"%s\"}\n",
      static_cast<unsigned>(APP_PROTOCOL_VERSION), static_cast<unsigned>(request_id),
      ok ? "true" : "false", ToString(res), snap.output_enabled ? "true" : "false",
      ToString(snap.state), ToString(snap.fault.code),
      static_cast<unsigned>(snap.enable_epoch), err_msg != nullptr ? err_msg : "");
  return SafeSnprintfLen(n, out_cap);
}

}  // namespace

// Body and output may alias (HTTP scratch buffer). Parse before writing.
size_t FormatMonitorHistory(const IAppFacade& facade, const char* line, size_t len,
                            uint32_t id, char* out, size_t cap) noexcept
{
  char name[12]{};
  uint32_t since = 0, session = 0;
  MonitorInput input{};
  if (!json::ExtractString(line, len, "channel", name, sizeof(name)) ||
      !json::ExtractUint32(line, len, "session", session) ||
      (json::HasField(line, len, "since") &&
       !json::ExtractUint32(line, len, "since", since)))
    return 0;
  if (std::strcmp(name, "power") == 0)
    input = MonitorInput::POWER;
  else if (std::strcmp(name, "voltage") == 0)
    input = MonitorInput::VOLTAGE;
  else if (std::strcmp(name, "current") == 0)
    input = MonitorInput::CURRENT;
  else
    return 0;

  const auto m = facade.GetPowerSnapshot().monitor;
  if (m.session != session) return 0;
  const auto& c = m.Channel(input);
  const uint32_t total = c.count - (c.above ? 1U : 0U);
  if (since > total) return 0;
  // Legacy clients expect the tail. New clients request contiguous pages from since.
  bool paged = false;
  (void)json::ExtractBool(line, len, "paged", paged);
  constexpr uint32_t page_size = 40U;
  if (!paged && total - since > MONITOR_HISTORY_SIZE)
    since = total - MONITOR_HISTORY_SIZE;
  const uint32_t end = paged && total - since > page_size ? since + page_size : total;
  json::Writer w(out, cap);
  w.Append(
      "{\"v\":1,\"request_id\":%u,\"ok\":true,\"session\":%u,\"total\":%u,\"next\":%u,"
      "\"events\":[",
      static_cast<unsigned>(id), static_cast<unsigned>(session),
      static_cast<unsigned>(total), static_cast<unsigned>(end));
  for (uint32_t i = since; i < end; ++i)
  {
    const MonitorEvent e = facade.GetMonitorEvent(input, i + 1);
    // The writer can wrap the ring while we're serializing. Never mix sessions or slots.
    if (e.session != session || e.number != i + 1) return 0;
    if (paged)
      w.Append("%s[%u,%u,%.9g,%u,%u]", i == since ? "" : ",",
               static_cast<unsigned>(e.start_ms), static_cast<unsigned>(e.duration_ms),
               static_cast<double>(e.peak), static_cast<unsigned>(e.points),
               static_cast<unsigned>(e.end_ms));
    else
      w.Append("%s[%u,%u,%.9g]", i == since ? "" : ",", static_cast<unsigned>(e.start_ms),
               static_cast<unsigned>(e.duration_ms), static_cast<double>(e.peak));
  }
  w.Append("]}\n");
  return w.Size();
}

bool ParseMonitor(const char* body, size_t len, ControlCommand& cmd) noexcept
{
  char action[12]{};
  if (!json::ExtractString(body, len, "action", action, sizeof(action))) return false;
  if (std::strcmp(action, "stop") == 0)
    cmd.type = CommandType::MONITOR_STOP;
  else if (std::strcmp(action, "reset") == 0)
    cmd.type = CommandType::MONITOR_RESET;
  else if (std::strcmp(action, "start") == 0)
  {
    cmd.type = CommandType::MONITOR_START;
    const auto limit = [&](const char* key, float& value)
    {
      if (!json::HasField(body, len, key)) return true;
      return json::ExtractFloat(body, len, key, value) && value >= 0.f;
    };
    return limit("power", cmd.limits.power) && limit("voltage", cmd.limits.voltage) &&
           limit("current", cmd.limits.current);
  }
  else
    return false;
  return true;
}

void ParseCalibration(const char* body, size_t len, ParsedCommand& cmd) noexcept
{
  cmd.kind = ParsedCmdKind::CAL_SHOW;
  const auto field = [&](const char* key, float& value, bool& present)
  {
    present = json::HasField(body, len, key);
    if (!present) return true;
    cmd.kind = ParsedCmdKind::CAL_SET;
    return json::ExtractFloat(body, len, key, value);
  };
  if (!field("shunt_gain", cmd.shunt_gain, cmd.has_shunt_gain) ||
      !field("voltage_gain", cmd.voltage_gain, cmd.has_voltage_gain) ||
      !field("current_offset_a", cmd.current_offset_a, cmd.has_current_offset) ||
      !field("voltage_offset_v", cmd.voltage_offset_v, cmd.has_voltage_offset))
    SetError(cmd, "invalid calibration number");
}

CommandResult ApplyCalibration(const ParsedCommand& cmd, IAppFacade& facade,
                               CommandSource source) noexcept
{
  if (cmd.kind != ParsedCmdKind::CAL_SET) return CommandResult::REJECTED_INVALID_ARG;
  CalibrationData cal = facade.GetSettings().calibration;
  if (cmd.has_shunt_gain) cal.shunt_gain = cmd.shunt_gain;
  if (cmd.has_voltage_gain) cal.voltage_gain = cmd.voltage_gain;
  if (cmd.has_current_offset) cal.current_offset_a = cmd.current_offset_a;
  if (cmd.has_voltage_offset) cal.voltage_offset_v = cmd.voltage_offset_v;
  return CalibrationData::IsValid(cal) ? facade.UpdateCalibration(cal, source)
                                       : CommandResult::REJECTED_INVALID_ARG;
}

void ParsePairJson(const char* line, size_t len, ParsedCommand& cmd) noexcept
{
  cmd.kind = ParsedCmdKind::PAIR_SET;
  cmd.pair_enable = true;
  if ((json::HasField(line, len, "enabled") &&
       !json::ExtractBool(line, len, "enabled", cmd.pair_enable)) ||
      (json::HasField(line, len, "clear_peer") &&
       !json::ExtractBool(line, len, "clear_peer", cmd.clear_peer)))
    SetError(cmd, "invalid pairing flags");
  if (cmd.clear_peer) cmd.pair_enable = false;
}

void ParseConfigJson(const char* line, size_t len, bool wifi_only,
                     ParsedCommand& cmd) noexcept
{
  const auto field = [&](const char* key, auto& value, bool& present)
  {
    present = json::HasField(line, len, key);
    return !present || json::ExtractString(line, len, key, value, sizeof(value));
  };
  if (!field("ap_ssid", cmd.ap_ssid, cmd.has_ap_ssid) ||
      !field("sta_ssid", cmd.sta_ssid, cmd.has_sta_ssid) ||
      !field("ap_pass", cmd.ap_pass, cmd.has_ap_pass) ||
      !field("sta_pass", cmd.sta_pass, cmd.has_sta_pass) ||
      !json::ValidateWifiCredentials(cmd.ap_ssid, !cmd.has_ap_ssid, cmd.ap_pass) ||
      !json::ValidateWifiCredentials(cmd.sta_ssid, true, cmd.sta_pass))
  {
    SetError(cmd, "invalid wifi credentials");
    return;
  }
  char mode[4] = {};
  if (!field(wifi_only ? "mode" : "wifi_mode", mode, cmd.has_wifi_mode))
  {
    SetError(cmd, "invalid wifi mode");
    return;
  }
  if (cmd.has_wifi_mode)
  {
    if (EqualsIgnoreCase(mode, "off"))
      cmd.wifi_mode = WifiMode::OFF;
    else if (EqualsIgnoreCase(mode, "ap"))
      cmd.wifi_mode = WifiMode::AP;
    else if (EqualsIgnoreCase(mode, "sta"))
      cmd.wifi_mode = WifiMode::STA;
    else
    {
      SetError(cmd, "invalid wifi mode");
      return;
    }
  }
  bool any = cmd.has_wifi_mode || cmd.has_ap_ssid || cmd.has_sta_ssid ||
             cmd.has_ap_pass || cmd.has_sta_pass;
  if (wifi_only)
  {
    cmd.has_wifi_enable = json::HasField(line, len, "enabled");
    cmd.wifi_enable = true;
    if (cmd.has_wifi_enable && !json::ExtractBool(line, len, "enabled", cmd.wifi_enable))
    {
      SetError(cmd, "invalid wifi enabled");
      return;
    }
    if (cmd.wifi_mode == WifiMode::OFF) cmd.wifi_enable = false;
    cmd.kind =
        any || cmd.has_wifi_enable ? ParsedCmdKind::WIFI_SET : ParsedCmdKind::WIFI_STATUS;
    return;
  }
  if (json::HasField(line, len, "rotation"))
  {
    uint32_t degrees = 0;
    if (!json::ExtractUint32(line, len, "rotation", degrees) ||
        (degrees != 90U && degrees != 270U))
    {
      SetError(cmd, "invalid rotation");
      return;
    }
    cmd.has_rotation = true;
    cmd.rotation = degrees == 90U ? DisplayRotation::DEG_90 : DisplayRotation::DEG_270;
    any = true;
  }
  if (json::ExtractFloat(line, len, "ovp_v", cmd.ovp_v))
  {
    cmd.has_ovp = true;
    any = true;
  }
  if (json::ExtractFloat(line, len, "uvp_v", cmd.uvp_v))
  {
    cmd.has_uvp = true;
    any = true;
  }
  if (json::ExtractBool(line, len, "uvp_enabled", cmd.uvp_enabled))
  {
    cmd.has_uvp_enabled = true;
    any = true;
  }
  if (json::ExtractFloat(line, len, "ocp_a", cmd.ocp_a))
  {
    cmd.has_ocp = true;
    any = true;
  }
  if (json::ExtractFloat(line, len, "otp_c", cmd.otp_c))
  {
    cmd.has_otp = true;
    any = true;
  }
  if (json::ExtractUint32(line, len, "remote_lease_ms", cmd.lease_ms))
  {
    cmd.has_lease_ms = true;
    any = true;
  }
  if (json::ExtractBool(line, len, "buzzer_mute", cmd.buzzer_muted))
  {
    cmd.has_buzzer_muted = true;
    any = true;
  }
  if (json::ExtractBool(line, len, "allow_remote_enable", cmd.allow_remote_enable))
  {
    cmd.has_allow_remote_enable = true;
    any = true;
  }
  if (json::ExtractBool(line, len, "allow_remote_fault_clear",
                        cmd.allow_remote_fault_clear))
  {
    cmd.has_allow_remote_fault_clear = true;
    any = true;
  }
  uint32_t ch = 0U;
  if (json::ExtractUint32(line, len, "espnow_channel", ch))
  {
    if (ch < 1U || ch > 14U)
    {
      SetError(cmd, "invalid espnow_channel");
      return;
    }
    cmd.has_espnow_channel = true;
    cmd.espnow_channel = static_cast<uint8_t>(ch);
    any = true;
  }
  cmd.kind = any ? ParsedCmdKind::CFG_SET : ParsedCmdKind::CFG_SHOW;
}

CommandResult ApplyConfig(const ParsedCommand& parsed, IAppFacade& facade,
                          CommandSource source, WifiRequest& request) noexcept
{
  request = {};
  SettingsData s = facade.GetSettings();
  const NetStatus net = facade.GetNetStatus();
  const bool wifi_only = parsed.kind == ParsedCmdKind::WIFI_SET;
  const bool was_enabled = s.wifi_enabled;
  const auto previous_mode = s.wifi_mode;
  if (parsed.has_wifi_mode || parsed.has_wifi_enable)
  {
    const bool enable =
        wifi_only ? parsed.wifi_enable : parsed.wifi_mode != WifiMode::OFF;
    s.SetWifi(enable, parsed.has_wifi_mode ? parsed.wifi_mode : previous_mode);
    request = {true, s.wifi_enabled, s.ActiveWifiMode()};
  }
  const auto update = [](auto& dst, const auto& value, bool present)
  {
    static_assert(sizeof(dst) == sizeof(value));
    if (!present || std::strcmp(dst, value) == 0) return false;
    std::memcpy(dst, value, sizeof(dst));
    return true;
  };
  const bool ap_ssid_changed = update(s.wifi_ap_ssid, parsed.ap_ssid, parsed.has_ap_ssid);
  const bool ap_pass_changed = update(s.wifi_ap_pass, parsed.ap_pass, parsed.has_ap_pass);
  const bool sta_ssid_changed =
      update(s.wifi_sta_ssid, parsed.sta_ssid, parsed.has_sta_ssid);
  const bool sta_pass_changed =
      update(s.wifi_sta_pass, parsed.sta_pass, parsed.has_sta_pass);
  const bool ap_changed = ap_ssid_changed || ap_pass_changed;
  const bool sta_changed = sta_ssid_changed || sta_pass_changed;
  const bool active_credentials_changed =
      net.wifi_enabled && ((net.mode == WifiMode::AP && ap_changed) ||
                           (net.mode == WifiMode::STA && sta_changed));
  if (!request.pending && active_credentials_changed)
  {
    request = {true, true, net.mode};
  }
  if (wifi_only && was_enabled == s.wifi_enabled && previous_mode == s.wifi_mode &&
      !ap_changed && !sta_changed)
    return CommandResult::OK;
  if (parsed.has_rotation) s.rotation = parsed.rotation;
  if (parsed.has_ovp)
  {
    s.protection.ovp_limit_v = parsed.ovp_v;
  }
  if (parsed.has_uvp)
  {
    s.protection.uvp_limit_v = parsed.uvp_v;
    if (!parsed.has_uvp_enabled)
    {
      s.protection.uvp_enabled = (parsed.uvp_v > 0.0f);
    }
  }
  if (parsed.has_uvp_enabled)
  {
    s.protection.uvp_enabled = parsed.uvp_enabled;
  }
  if (parsed.has_ocp)
  {
    s.protection.ocp_limit_a = parsed.ocp_a;
  }
  if (parsed.has_otp)
  {
    s.protection.otp_die_limit_c = parsed.otp_c;
  }
  if (parsed.has_lease_ms)
  {
    s.protection.remote_lease_timeout_ms = parsed.lease_ms;
  }
  if (parsed.has_buzzer_muted)
  {
    s.buzzer_muted = parsed.buzzer_muted;
  }
  if (parsed.has_allow_remote_enable)
  {
    s.allow_remote_enable = parsed.allow_remote_enable;
  }
  if (parsed.has_allow_remote_fault_clear)
  {
    s.allow_remote_fault_clear = parsed.allow_remote_fault_clear;
  }
  if (parsed.has_espnow_channel)
  {
    s.espnow_channel = parsed.espnow_channel;
  }
  return SettingsData::IsValid(s, s.board_variant) ? facade.UpdateSettings(s, source)
                                                   : CommandResult::REJECTED_INVALID_ARG;
}

ParsedCommand UsbConsoleProcessor::ParseLine(const char* line, size_t len) noexcept
{
  ParsedCommand cmd{};
  if (line == nullptr)
  {
    cmd.kind = ParsedCmdKind::EMPTY;
    return cmd;
  }
  if (len > kMaxLineBytes)
  {
    SetError(cmd, "line too long");
    return cmd;
  }

  size_t begin = 0U;
  while (begin < len && json::IsWs(line[begin]))
  {
    ++begin;
  }
  size_t end = len;
  while (end > begin && json::IsWs(line[end - 1U]))
  {
    --end;
  }
  if (begin >= end)
  {
    cmd.kind = ParsedCmdKind::EMPTY;
    return cmd;
  }

  const char* trimmed = line + begin;
  const size_t trimmed_len = end - begin;
  if (trimmed[0] == '{')
  {
    return ParseJsonLine(trimmed, trimmed_len);
  }
  return ParseHumanCli(trimmed, trimmed_len);
}

ParsedCommand UsbConsoleProcessor::ParseJsonLine(const char* line, size_t len) noexcept
{
  ParsedCommand cmd{};
  cmd.protocol = ConsoleProtocolMode::JSON_LINE;

  if (!json::HasValidObjectBraces(line, len))
  {
    SetError(cmd, "malformed json object");
    return cmd;
  }

  uint32_t ver = APP_PROTOCOL_VERSION;
  if (json::ExtractUint32(line, len, "v", ver) ||
      json::ExtractUint32(line, len, "version", ver))
  {
    cmd.protocol_version = ver;
    if (ver != APP_PROTOCOL_VERSION)
    {
      SetError(cmd, "unsupported protocol version");
      return cmd;
    }
  }

  (void)json::ExtractUint32(line, len, "request_id", cmd.request_id);

  char op[32] = {};
  if (!json::ExtractString(line, len, "cmd", op, sizeof(op)))
  {
    SetError(cmd, "missing cmd");
    return cmd;
  }

  if (EqualsIgnoreCase(op, "help"))
  {
    cmd.kind = ParsedCmdKind::HELP;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "status"))
  {
    cmd.kind = ParsedCmdKind::STATUS;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "output"))
  {
    bool enabled = false;
    if (!json::ExtractBool(line, len, "enabled", enabled))
    {
      SetError(cmd, "output requires boolean enabled");
      return cmd;
    }
    cmd.kind = ParsedCmdKind::OUTPUT_SET;
    cmd.output_enabled = enabled;
    cmd.has_output_enabled = true;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "clear_fault") || EqualsIgnoreCase(op, "clear"))
  {
    cmd.kind = ParsedCmdKind::CLEAR_FAULT;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "reset_energy"))
  {
    cmd.kind = ParsedCmdKind::RESET_ENERGY;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "monitor_history"))
  {
    cmd.kind = ParsedCmdKind::MONITOR_HISTORY;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "monitor"))
  {
    cmd.kind = ParsedCmdKind::MONITOR;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "calibrate") || EqualsIgnoreCase(op, "cal"))
  {
    ParseCalibration(line, len, cmd);
    return cmd;
  }
  if (EqualsIgnoreCase(op, "settings") || EqualsIgnoreCase(op, "cfg"))
  {
    ParseConfigJson(line, len, false, cmd);
    return cmd;
  }
  if (EqualsIgnoreCase(op, "diagnostics"))
  {
    cmd.kind = ParsedCmdKind::DIAGNOSTICS;
    return cmd;
  }
  if (EqualsIgnoreCase(op, "display"))
  {
    cmd.kind = ParsedCmdKind::DISPLAY;
    if (!json::ExtractString(line, len, "action", cmd.action, sizeof(cmd.action)))
      SetError(cmd, "invalid display action");
    return cmd;
  }
  if (EqualsIgnoreCase(op, "stream"))
  {
    cmd.kind = ParsedCmdKind::STREAM_SET;
    cmd.stream_mode = StreamMode::JSON;
    cmd.stream_interval_ms = 200U;
    char mode_str[16] = {};
    if (json::ExtractString(line, len, "mode", mode_str, sizeof(mode_str)))
    {
      if (EqualsIgnoreCase(mode_str, "off"))
      {
        cmd.stream_mode = StreamMode::OFF;
      }
      else if (EqualsIgnoreCase(mode_str, "human"))
      {
        cmd.stream_mode = StreamMode::HUMAN;
      }
      else if (EqualsIgnoreCase(mode_str, "json"))
      {
        cmd.stream_mode = StreamMode::JSON;
      }
      else
      {
        SetError(cmd, "invalid stream mode");
        return cmd;
      }
    }
    uint32_t interval = 0U;
    if (json::ExtractUint32(line, len, "interval_ms", interval))
    {
      if (interval == 0U)
      {
        cmd.stream_mode = StreamMode::OFF;
      }
      else
      {
        if (interval < kMinStreamIntervalMs)
        {
          interval = kMinStreamIntervalMs;
        }
        if (interval > kMaxStreamIntervalMs)
        {
          interval = kMaxStreamIntervalMs;
        }
        cmd.stream_interval_ms = interval;
      }
    }
    return cmd;
  }
  if (EqualsIgnoreCase(op, "bench"))
  {
    cmd.kind = ParsedCmdKind::BENCH_SET;
    bool en = false;
    if (json::ExtractBool(line, len, "enabled", en))
    {
      cmd.bench_toggle = false;
      cmd.bench_enable = en;
    }
    else
    {
      cmd.bench_toggle = true;
    }
    return cmd;
  }
  if (EqualsIgnoreCase(op, "wifi"))
  {
    ParseConfigJson(line, len, true, cmd);
    return cmd;
  }
  if (EqualsIgnoreCase(op, "pair"))
  {
    ParsePairJson(line, len, cmd);
    return cmd;
  }

  SetError(cmd, "unknown cmd");
  return cmd;
}

ParsedCommand UsbConsoleProcessor::ParseHumanCli(const char* line, size_t len) noexcept
{
  ParsedCommand cmd{};
  cmd.protocol = ConsoleProtocolMode::HUMAN_CLI;

  char copy[kMaxLineBytes + 1U] = {};
  std::memcpy(copy, line, len);
  copy[len] = '\0';

  const char* argv[16] = {};
  size_t argc = 0U;
  char* p = copy;
  while (*p != '\0' && argc < 16U)
  {
    while (*p != '\0' && json::IsWs(*p))
    {
      ++p;
    }
    if (*p == '\0')
    {
      break;
    }
    argv[argc++] = p;
    while (*p != '\0' && !json::IsWs(*p))
    {
      ++p;
    }
    if (*p != '\0')
    {
      *p++ = '\0';
    }
  }

  if (argc == 0U)
  {
    cmd.kind = ParsedCmdKind::EMPTY;
    return cmd;
  }

  if (EqualsIgnoreCase(argv[0], "help") || EqualsIgnoreCase(argv[0], "?"))
  {
    cmd.kind = ParsedCmdKind::HELP;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "status") || EqualsIgnoreCase(argv[0], "stat"))
  {
    cmd.kind = ParsedCmdKind::STATUS;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "on"))
  {
    cmd.kind = ParsedCmdKind::OUTPUT_SET;
    cmd.output_enabled = true;
    cmd.has_output_enabled = true;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "off"))
  {
    cmd.kind = ParsedCmdKind::OUTPUT_SET;
    cmd.output_enabled = false;
    cmd.has_output_enabled = true;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "clear"))
  {
    cmd.kind = ParsedCmdKind::CLEAR_FAULT;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "cal"))
  {
    if (argc == 1U || (argc == 2U && EqualsIgnoreCase(argv[1], "show")))
    {
      cmd.kind = ParsedCmdKind::CAL_SHOW;
      return cmd;
    }
    if ((argc - 1U) % 2U != 0U)
    {
      SetError(cmd, "usage: cal [shunt|volt|coff|voff <val>]");
      return cmd;
    }
    for (size_t i = 1U; i + 1U < argc; i += 2U)
    {
      float v = 0.0f;
      if (!ParseStrictFloat(argv[i + 1U], v))
      {
        SetError(cmd, "invalid calibration number");
        return cmd;
      }
      if (EqualsIgnoreCase(argv[i], "shunt") || EqualsIgnoreCase(argv[i], "shunt_gain"))
      {
        cmd.has_shunt_gain = true;
        cmd.shunt_gain = v;
      }
      else if (EqualsIgnoreCase(argv[i], "volt") ||
               EqualsIgnoreCase(argv[i], "voltage_gain"))
      {
        cmd.has_voltage_gain = true;
        cmd.voltage_gain = v;
      }
      else if (EqualsIgnoreCase(argv[i], "coff") ||
               EqualsIgnoreCase(argv[i], "current_offset_a"))
      {
        cmd.has_current_offset = true;
        cmd.current_offset_a = v;
      }
      else if (EqualsIgnoreCase(argv[i], "voff") ||
               EqualsIgnoreCase(argv[i], "voltage_offset_v"))
      {
        cmd.has_voltage_offset = true;
        cmd.voltage_offset_v = v;
      }
      else
      {
        SetError(cmd, "unknown cal key");
        return cmd;
      }
    }
    cmd.kind = ParsedCmdKind::CAL_SET;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "cfg"))
  {
    if (argc == 1U || (argc == 2U && EqualsIgnoreCase(argv[1], "show")))
    {
      cmd.kind = ParsedCmdKind::CFG_SHOW;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "reset_energy"))
    {
      cmd.kind = ParsedCmdKind::RESET_ENERGY;
      return cmd;
    }
    if ((argc - 1U) % 2U != 0U)
    {
      SetError(cmd, "usage: cfg [ovp|uvp|ocp|otp|lease|mute|ch <val>]");
      return cmd;
    }
    for (size_t i = 1U; i + 1U < argc; i += 2U)
    {
      const char* k = argv[i];
      const char* val_s = argv[i + 1U];
      if (EqualsIgnoreCase(k, "ovp"))
      {
        if (!ParseStrictFloat(val_s, cmd.ovp_v))
        {
          SetError(cmd, "invalid ovp value");
          return cmd;
        }
        cmd.has_ovp = true;
      }
      else if (EqualsIgnoreCase(k, "uvp"))
      {
        if (!ParseStrictFloat(val_s, cmd.uvp_v))
        {
          SetError(cmd, "invalid uvp value");
          return cmd;
        }
        cmd.has_uvp = true;
      }
      else if (EqualsIgnoreCase(k, "uvp_en"))
      {
        if (!ParseBoolToken(val_s, cmd.uvp_enabled))
        {
          SetError(cmd, "invalid uvp_en value");
          return cmd;
        }
        cmd.has_uvp_enabled = true;
      }
      else if (EqualsIgnoreCase(k, "ocp"))
      {
        if (!ParseStrictFloat(val_s, cmd.ocp_a))
        {
          SetError(cmd, "invalid ocp value");
          return cmd;
        }
        cmd.has_ocp = true;
      }
      else if (EqualsIgnoreCase(k, "otp"))
      {
        if (!ParseStrictFloat(val_s, cmd.otp_c))
        {
          SetError(cmd, "invalid otp value");
          return cmd;
        }
        cmd.has_otp = true;
      }
      else if (EqualsIgnoreCase(k, "lease"))
      {
        if (!ParseStrictUint32(val_s, cmd.lease_ms))
        {
          SetError(cmd, "invalid lease value");
          return cmd;
        }
        cmd.has_lease_ms = true;
      }
      else if (EqualsIgnoreCase(k, "mute"))
      {
        if (!ParseBoolToken(val_s, cmd.buzzer_muted))
        {
          SetError(cmd, "invalid mute value");
          return cmd;
        }
        cmd.has_buzzer_muted = true;
      }
      else if (EqualsIgnoreCase(k, "remote_en"))
      {
        if (!ParseBoolToken(val_s, cmd.allow_remote_enable))
        {
          SetError(cmd, "invalid remote_en value");
          return cmd;
        }
        cmd.has_allow_remote_enable = true;
      }
      else if (EqualsIgnoreCase(k, "remote_clr"))
      {
        if (!ParseBoolToken(val_s, cmd.allow_remote_fault_clear))
        {
          SetError(cmd, "invalid remote_clr value");
          return cmd;
        }
        cmd.has_allow_remote_fault_clear = true;
      }
      else if (EqualsIgnoreCase(k, "ch") || EqualsIgnoreCase(k, "channel"))
      {
        uint32_t ch = 0U;
        if (!ParseStrictUint32(val_s, ch) || ch < 1U || ch > 14U)
        {
          SetError(cmd, "invalid channel (1..14)");
          return cmd;
        }
        cmd.has_espnow_channel = true;
        cmd.espnow_channel = static_cast<uint8_t>(ch);
      }
      else
      {
        SetError(cmd, "unknown cfg key");
        return cmd;
      }
    }
    cmd.kind = ParsedCmdKind::CFG_SET;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "stream"))
  {
    cmd.kind = ParsedCmdKind::STREAM_SET;
    cmd.stream_interval_ms = 200U;
    if (argc == 1U)
    {
      cmd.stream_mode = StreamMode::HUMAN;
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "off") || EqualsIgnoreCase(argv[1], "0"))
    {
      cmd.stream_mode = StreamMode::OFF;
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "json"))
    {
      cmd.stream_mode = StreamMode::JSON;
      if (argc >= 3U)
      {
        uint32_t ms = 200U;
        if (!ParseStrictUint32(argv[2], ms))
        {
          SetError(cmd, "invalid stream interval");
          return cmd;
        }
        cmd.stream_interval_ms =
            (ms < kMinStreamIntervalMs)
                ? kMinStreamIntervalMs
                : ((ms > kMaxStreamIntervalMs) ? kMaxStreamIntervalMs : ms);
      }
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "on") || EqualsIgnoreCase(argv[1], "human"))
    {
      cmd.stream_mode = StreamMode::HUMAN;
      if (argc >= 3U)
      {
        uint32_t ms = 200U;
        if (!ParseStrictUint32(argv[2], ms))
        {
          SetError(cmd, "invalid stream interval");
          return cmd;
        }
        cmd.stream_interval_ms =
            (ms < kMinStreamIntervalMs)
                ? kMinStreamIntervalMs
                : ((ms > kMaxStreamIntervalMs) ? kMaxStreamIntervalMs : ms);
      }
      return cmd;
    }
    uint32_t ms = 200U;
    if (ParseStrictUint32(argv[1], ms))
    {
      cmd.stream_mode = StreamMode::HUMAN;
      cmd.stream_interval_ms =
          (ms < kMinStreamIntervalMs)
              ? kMinStreamIntervalMs
              : ((ms > kMaxStreamIntervalMs) ? kMaxStreamIntervalMs : ms);
      return cmd;
    }
    SetError(cmd, "usage: stream [off|on|json] [ms]");
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "bench"))
  {
    if (argc == 2U && EqualsIgnoreCase(argv[1], "lcd"))
    {
      cmd.kind = ParsedCmdKind::BENCH_LCD;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "beep"))
    {
      cmd.kind = ParsedCmdKind::BENCH_BEEP;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "status"))
    {
      cmd.kind = ParsedCmdKind::BENCH_STATUS;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "prev"))
    {
      cmd.kind = ParsedCmdKind::BENCH_PREV;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "next"))
    {
      cmd.kind = ParsedCmdKind::BENCH_NEXT;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "rotate"))
    {
      cmd.kind = ParsedCmdKind::DISPLAY;
      std::strcpy(cmd.action, "rotate");
      return cmd;
    }
    cmd.kind = ParsedCmdKind::BENCH_SET;
    if (argc == 1U || EqualsIgnoreCase(argv[1], "toggle"))
    {
      cmd.bench_toggle = true;
      return cmd;
    }
    bool en = false;
    if (!ParseBoolToken(argv[1], en))
    {
      SetError(cmd, "usage: bench [status|prev|next|rotate|lcd|beep|on|off|toggle]");
      return cmd;
    }
    cmd.bench_toggle = false;
    cmd.bench_enable = en;
    return cmd;
  }
  if (EqualsIgnoreCase(argv[0], "wifi"))
  {
    if (argc == 1U || EqualsIgnoreCase(argv[1], "status"))
    {
      cmd.kind = ParsedCmdKind::WIFI_STATUS;
      return cmd;
    }
    if (argc == 2U && EqualsIgnoreCase(argv[1], "forget"))
    {
      cmd.kind = ParsedCmdKind::PAIR_SET;
      cmd.clear_peer = true;
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "cfg"))
    {
      const bool sta = argc >= 3U && EqualsIgnoreCase(argv[2], "sta");
      const char* pass = argc == 5U ? argv[4] : "";
      if ((argc != 4U && argc != 5U) || (!sta && !EqualsIgnoreCase(argv[2], "ap")) ||
          !json::ValidateWifiCredentials(argv[3], sta, pass))
      {
        SetError(cmd, "usage: wifi cfg ap|sta <ssid> [pass]");
        return cmd;
      }
      cmd.kind = ParsedCmdKind::WIFI_SET;
      cmd.has_sta_ssid = cmd.has_sta_pass = sta;
      cmd.has_ap_ssid = cmd.has_ap_pass = !sta;
      std::strcpy(sta ? cmd.sta_ssid : cmd.ap_ssid, argv[3]);
      std::strcpy(sta ? cmd.sta_pass : cmd.ap_pass, pass);
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "off"))
    {
      cmd.kind = ParsedCmdKind::WIFI_SET;
      cmd.has_wifi_mode = true;
      cmd.wifi_enable = false;
      cmd.wifi_mode = WifiMode::OFF;
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "ap"))
    {
      cmd.kind = ParsedCmdKind::WIFI_SET;
      cmd.has_wifi_mode = true;
      cmd.wifi_enable = true;
      cmd.wifi_mode = WifiMode::AP;
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "sta"))
    {
      cmd.kind = ParsedCmdKind::WIFI_SET;
      cmd.has_wifi_mode = true;
      cmd.wifi_enable = true;
      cmd.wifi_mode = WifiMode::STA;
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "pair"))
    {
      cmd.kind = ParsedCmdKind::PAIR_SET;
      cmd.pair_enable = true;
      if (argc >= 3U)
      {
        bool en = true;
        if (!ParseBoolToken(argv[2], en))
        {
          SetError(cmd, "usage: wifi pair [on|off]");
          return cmd;
        }
        cmd.pair_enable = en;
      }
      return cmd;
    }
    if (EqualsIgnoreCase(argv[1], "unpair"))
    {
      cmd.kind = ParsedCmdKind::PAIR_SET;
      cmd.pair_enable = false;
      return cmd;
    }
    SetError(cmd, "usage: wifi [status|off|ap|sta|pair|unpair|forget|cfg]");
    return cmd;
  }

  SetError(cmd, "unknown command (type 'help')");
  return cmd;
}

size_t UsbConsoleProcessor::FormatStatusJson(const PowerSnapshot& snap,
                                             const NetStatus& net, uint32_t request_id,
                                             char* out_buf, size_t out_cap,
                                             DisplayRotation rotation) noexcept
{
  json::Writer out(out_buf, out_cap);
  out.Append(
      "{\"v\":%u,\"request_id\":%u,\"ok\":true,\"board\":\"%s\","
      "\"output_enabled\":%s,\"state\":\"%s\",\"fault\":\"%s\",\"fault_code\":%u,"
      "\"enable_epoch\":%u,\"source\":\"%s\",\"valid\":%s,"
      "\"v_v\":%s,\"i_a\":%s,\"p_w\":%s,\"mah\":%s,\"mwh\":%s,"
      "\"age_ms\":%u,\"hz\":%s,\"wifi\":\"%s\",\"ip\":\"%.15s\","
      "\"ts_ms\":%u,\"seq\":%u,\"die_temp_c\":%s,\"has_die_temp\":%s,"
      "\"peak_v\":%s,\"peak_i\":%s,\"peak_p\":%s,"
      "\"fault_peak\":%s,\"fault_threshold\":%s,\"condition_cleared\":%s,"
      "\"buzzer_muted\":%s,",
      static_cast<unsigned>(APP_PROTOCOL_VERSION), static_cast<unsigned>(request_id),
      ToString(snap.board_variant), snap.output_enabled ? "true" : "false",
      ToString(snap.state), ToString(snap.fault.code),
      static_cast<unsigned>(snap.fault.code), static_cast<unsigned>(snap.enable_epoch),
      ToString(snap.last_control_source), snap.sample.valid ? "true" : "false",
      StatusNumber(snap.sample.bus_voltage_v, 4).text,
      StatusNumber(snap.sample.current_a, 4).text,
      StatusNumber(snap.sample.power_w, 3).text, StatusNumber(snap.energy.mah, 3).text,
      StatusNumber(snap.energy.mwh, 3).text, static_cast<unsigned>(snap.sample_age_ms),
      StatusNumber(snap.energy.effective_sample_hz, 1).text, ToString(net.mode), net.ip,
      static_cast<unsigned>(snap.sample.valid ? snap.sample.timestamp_ms : snap.now_ms),
      static_cast<unsigned>(snap.sample.seq),
      StatusNumber(snap.sample.die_temp_c, 2).text,
      snap.sample.has_die_temp ? "true" : "false",
      StatusNumber(snap.energy.peak_voltage_v, 4).text,
      StatusNumber(snap.energy.peak_current_a, 4).text,
      StatusNumber(snap.energy.peak_power_w, 3).text,
      StatusNumber(snap.fault.trigger_value, 3).text,
      StatusNumber(snap.fault.threshold_value, 3).text,
      snap.fault.condition_cleared ? "true" : "false",
      snap.buzzer_muted ? "true" : "false");
  out.Append(
      "\"local_confirmed\":%s,\"remote_lease_active\":%s,\"remote_lease_remaining_ms\":%"
      "u,",
      json::Bool(snap.fault.local_confirmed), json::Bool(snap.remote_lease_active),
      static_cast<unsigned>(snap.remote_lease_remaining_ms));
  out.AppendNetwork(net);
  out.AppendMonitor(snap.monitor);
  out.Append(
      ",\"sensor\":\"%s\",\"sensor_online\":%s,\"shunt_v\":%s,\"on_duration_ms\":%u,"
      "\"active_runtime_ms\":%u,\"poll_hz\":%s,\"valid_samples\":%u,\"rotation\":%u}\n",
      ToString(snap.sample.source), json::Bool(snap.sensor_online),
      StatusNumber(snap.sample.shunt_voltage_v, 6).text,
      static_cast<unsigned>(snap.on_duration_ms),
      static_cast<unsigned>(snap.energy.active_runtime_ms),
      StatusNumber(snap.energy.poll_hz, 1).text,
      static_cast<unsigned>(snap.energy.valid_samples),
      static_cast<unsigned>(json::RotationDegrees(rotation)));
  return out.Size();
}

size_t UsbConsoleProcessor::FormatStatusHuman(const PowerSnapshot& snap,
                                              const NetStatus& net, char* out_buf,
                                              size_t out_cap) noexcept
{
  if (out_buf == nullptr || out_cap == 0U)
  {
    return 0U;
  }
  const int n = std::snprintf(
      out_buf, out_cap,
      "[%s] state=%s out=%s fault=%s V=%.3fV I=%.3fA P=%.2fW E=%.2fmWh/%.2fmAh "
      "age=%ums hz=%.1f wifi=%s(%s) remote=%s\n",
      ToString(snap.board_variant), ToString(snap.state),
      snap.output_enabled ? "ON" : "OFF", ToString(snap.fault.code),
      static_cast<double>(snap.sample.bus_voltage_v),
      static_cast<double>(snap.sample.current_a),
      static_cast<double>(snap.sample.power_w), snap.energy.mwh, snap.energy.mah,
      static_cast<unsigned>(snap.sample_age_ms),
      static_cast<double>(snap.energy.effective_sample_hz), ToString(net.mode), net.ip,
      net.remote.paired ? (net.remote.link_alive ? "LINKED" : "LOST") : "NONE");
  return SafeSnprintfLen(n, out_cap);
}

size_t UsbConsoleProcessor::ProcessLine(const char* line, size_t len, IAppFacade& facade,
                                        char* out_buf, size_t out_cap) noexcept
{
  if (out_buf == nullptr || out_cap == 0U)
  {
    return 0U;
  }
  out_buf[0] = '\0';

  const ParsedCommand parsed = ParseLine(line, len);
  if (parsed.kind == ParsedCmdKind::EMPTY)
  {
    return 0U;
  }

  const bool is_json = (parsed.protocol == ConsoleProtocolMode::JSON_LINE);
  if (parsed.kind == ParsedCmdKind::INVALID)
  {
    if (is_json)
    {
      const PowerSnapshot snap = facade.GetPowerSnapshot();
      return FormatResultJson(parsed.request_id, CommandResult::REJECTED_INVALID_ARG,
                              snap, parsed.error_msg, out_buf, out_cap);
    }
    const int n = std::snprintf(out_buf, out_cap, "ERR: %s\n", parsed.error_msg);
    return SafeSnprintfLen(n, out_cap);
  }

  switch (parsed.kind)
  {
    case ParsedCmdKind::HELP:
    {
      if (is_json)
      {
        const int n = std::snprintf(
            out_buf, out_cap,
            "{\"v\":%u,\"request_id\":%u,\"ok\":true,\"cmds\":[\"help\",\"status\","
            "\"output\",\"clear_fault\",\"calibrate\",\"settings\",\"reset_energy\","
            "\"monitor\",\"monitor_history\","
            "\"stream\",\"bench\",\"diagnostics\",\"display\",\"wifi\",\"pair\"]}\n",
            static_cast<unsigned>(APP_PROTOCOL_VERSION),
            static_cast<unsigned>(parsed.request_id));
        return SafeSnprintfLen(n, out_cap);
      }
      const int n = std::snprintf(
          out_buf, out_cap,
          "Commands: help | status | on | off | clear | cal [shunt|volt|coff|voff v] | "
          "cfg [ovp|uvp|ocp|otp|lease|mute|ch v|reset_energy] | stream [off|on|json ms] "
          "| "
          "bench [status|prev|next|rotate|lcd|beep|on|off|toggle] | wifi "
          "[status|off|ap|sta|pair|unpair|forget] | wifi cfg ap|sta <ssid> [pass] "
          "(omit pass for open Wi-Fi)\n");
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::STATUS:
    {
      const PowerSnapshot snap = facade.GetPowerSnapshot();
      const NetStatus net = facade.GetNetStatus();
      return is_json ? FormatStatusJson(snap, net, parsed.request_id, out_buf, out_cap,
                                        facade.GetSettings().rotation)
                     : FormatStatusHuman(snap, net, out_buf, out_cap);
    }

    case ParsedCmdKind::OUTPUT_SET:
    {
      CommandResult res = CommandResult::OK;
      if (!parsed.output_enabled)
      {
        // Unconditional immediate hardware shutdown path first.
        facade.RequestEmergencyOff(CommandSource::USB_CONSOLE, parsed.request_id);
        ControlCommand ctrl{};
        ctrl.type = CommandType::SET_OUTPUT;
        ctrl.source = CommandSource::USB_CONSOLE;
        ctrl.request_id = parsed.request_id;
        ctrl.timestamp_ms = facade.NowMs();
        ctrl.enabled = false;
        res = facade.SubmitCommand(ctrl);
      }
      else
      {
        ControlCommand ctrl{};
        ctrl.type = CommandType::SET_OUTPUT;
        ctrl.source = CommandSource::USB_CONSOLE;
        ctrl.request_id = parsed.request_id;
        ctrl.expected_epoch = facade.GetPowerSnapshot().enable_epoch;
        ctrl.timestamp_ms = facade.NowMs();
        ctrl.enabled = true;
        res = facade.SubmitCommand(ctrl);
      }
      const PowerSnapshot after = facade.GetPowerSnapshot();
      if (is_json)
      {
        return FormatResultJson(parsed.request_id, res, after, "", out_buf, out_cap);
      }
      const int n =
          std::snprintf(out_buf, out_cap, "output=%s result=%s state=%s fault=%s\n",
                        after.output_enabled ? "ON" : "OFF", ToString(res),
                        ToString(after.state), ToString(after.fault.code));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::CLEAR_FAULT:
    {
      ControlCommand ctrl{};
      ctrl.type = CommandType::CLEAR_FAULT;
      ctrl.source = CommandSource::USB_CONSOLE;
      ctrl.request_id = parsed.request_id;
      ctrl.timestamp_ms = facade.NowMs();
      ctrl.local_confirmed = false;
      const CommandResult res = facade.SubmitCommand(ctrl);
      const PowerSnapshot after = facade.GetPowerSnapshot();
      if (is_json)
      {
        return FormatResultJson(parsed.request_id, res, after, "", out_buf, out_cap);
      }
      const int n =
          std::snprintf(out_buf, out_cap, "clear result=%s state=%s fault=%s\n",
                        ToString(res), ToString(after.state), ToString(after.fault.code));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::CAL_SHOW:
    {
      const SettingsData s = facade.GetSettings();
      if (is_json)
      {
        const int n =
            std::snprintf(out_buf, out_cap,
                          "{\"v\":%u,\"request_id\":%u,\"ok\":true,\"shunt_gain\":%.9g,"
                          "\"voltage_gain\":%.9g,\"current_offset_a\":%.9g,"
                          "\"voltage_offset_v\":%.9g}\n",
                          static_cast<unsigned>(APP_PROTOCOL_VERSION),
                          static_cast<unsigned>(parsed.request_id),
                          static_cast<double>(s.calibration.shunt_gain),
                          static_cast<double>(s.calibration.voltage_gain),
                          static_cast<double>(s.calibration.current_offset_a),
                          static_cast<double>(s.calibration.voltage_offset_v));
        return SafeSnprintfLen(n, out_cap);
      }
      const int n =
          std::snprintf(out_buf, out_cap,
                        "cal shunt_gain=%.9g voltage_gain=%.9g current_offset_a=%.9g "
                        "voltage_offset_v=%.9g\n",
                        static_cast<double>(s.calibration.shunt_gain),
                        static_cast<double>(s.calibration.voltage_gain),
                        static_cast<double>(s.calibration.current_offset_a),
                        static_cast<double>(s.calibration.voltage_offset_v));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::MONITOR_HISTORY:
    {
      const auto n =
          FormatMonitorHistory(facade, line, len, parsed.request_id, out_buf, out_cap);
      if (n) return n;
      return FormatResultJson(parsed.request_id, CommandResult::REJECTED_INVALID_ARG,
                              facade.GetPowerSnapshot(), "invalid or expired history",
                              out_buf, out_cap);
    }
    case ParsedCmdKind::MONITOR:
    {
      ControlCommand cmd{};
      cmd.source = CommandSource::USB_CONSOLE;
      cmd.request_id = parsed.request_id;
      const auto res = ParseMonitor(line, len, cmd) ? facade.SubmitCommand(cmd)
                                                    : CommandResult::REJECTED_INVALID_ARG;
      return FormatResultJson(parsed.request_id, res, facade.GetPowerSnapshot(), "",
                              out_buf, out_cap);
    }

    case ParsedCmdKind::CAL_SET:
    {
      const auto res = ApplyCalibration(parsed, facade, CommandSource::USB_CONSOLE);
      const PowerSnapshot after = facade.GetPowerSnapshot();
      if (is_json)
      {
        return FormatResultJson(parsed.request_id, res, after, "", out_buf, out_cap);
      }
      const int n =
          std::snprintf(out_buf, out_cap, "cal update result=%s\n", ToString(res));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::CFG_SHOW:
    {
      const SettingsData s = facade.GetSettings();
      if (is_json)
      {
        json::Writer out(out_buf, out_cap);
        out.Append("{\"v\":%u,\"request_id\":%u,\"ok\":true,",
                   static_cast<unsigned>(APP_PROTOCOL_VERSION),
                   static_cast<unsigned>(parsed.request_id));
        out.AppendSettings(s);
        out.Append("}\n");
        return out.Size();
      }
      const int n = std::snprintf(
          out_buf, out_cap,
          "cfg ovp=%.2fV uvp=%.2fV(%s) ocp=%.2fA otp=%.1fC lease=%ums mute=%s ch=%u\n",
          static_cast<double>(s.protection.ovp_limit_v),
          static_cast<double>(s.protection.uvp_limit_v),
          s.protection.uvp_enabled ? "on" : "off",
          static_cast<double>(s.protection.ocp_limit_a),
          static_cast<double>(s.protection.otp_die_limit_c),
          static_cast<unsigned>(s.protection.remote_lease_timeout_ms),
          s.buzzer_muted ? "1" : "0", static_cast<unsigned>(s.espnow_channel));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::CFG_SET:
    case ParsedCmdKind::WIFI_SET:
    {
      WifiRequest request{};
      constexpr auto source = CommandSource::USB_CONSOLE;
      CommandResult res = ApplyConfig(parsed, facade, source, request);
      // UpdateSettings commits runtime values before attempting persistence.
      if (request.pending &&
          (res == CommandResult::OK || res == CommandResult::REJECTED_STORAGE_ERR))
      {
        const auto queued =
            facade.RequestWifiEnable(request.enable, request.mode, source);
        if (res == CommandResult::OK) res = queued;
      }
      if (is_json)
        return FormatResultJson(parsed.request_id, res, facade.GetPowerSnapshot(), "",
                                out_buf, out_cap);
      if (parsed.kind == ParsedCmdKind::WIFI_SET && request.pending)
        return SafeSnprintfLen(std::snprintf(out_buf, out_cap, "wifi mode=%s result=%s\n",
                                             ToString(request.mode), ToString(res)),
                               out_cap);
      return SafeSnprintfLen(
          std::snprintf(out_buf, out_cap, "cfg update result=%s\n", ToString(res)),
          out_cap);
    }

    case ParsedCmdKind::RESET_ENERGY:
    {
      const CommandResult res = facade.ResetEnergy(CommandSource::USB_CONSOLE);
      const PowerSnapshot after = facade.GetPowerSnapshot();
      if (is_json)
      {
        return FormatResultJson(parsed.request_id, res, after, "", out_buf, out_cap);
      }
      const int n =
          std::snprintf(out_buf, out_cap, "reset_energy result=%s\n", ToString(res));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::STREAM_SET:
    {
      if (parsed.stream_mode == StreamMode::OFF) facade.CheckpointMonitor();
      stream_mode_ = parsed.stream_mode;
      stream_interval_ms_ = parsed.stream_interval_ms;
      last_stream_ms_ = facade.NowMs();
      if (is_json)
      {
        const char* mstr = (stream_mode_ == StreamMode::OFF)
                               ? "off"
                               : ((stream_mode_ == StreamMode::JSON) ? "json" : "human");
        const int n =
            std::snprintf(out_buf, out_cap,
                          "{\"v\":%u,\"request_id\":%u,\"ok\":true,\"stream\":\"%s\","
                          "\"interval_ms\":%u}\n",
                          static_cast<unsigned>(APP_PROTOCOL_VERSION),
                          static_cast<unsigned>(parsed.request_id), mstr,
                          static_cast<unsigned>(stream_interval_ms_));
        return SafeSnprintfLen(n, out_cap);
      }
      const int n =
          std::snprintf(out_buf, out_cap, "stream mode=%s interval=%ums\n",
                        (stream_mode_ == StreamMode::OFF)
                            ? "off"
                            : ((stream_mode_ == StreamMode::JSON) ? "json" : "human"),
                        static_cast<unsigned>(stream_interval_ms_));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::DIAGNOSTICS:
      return FormatDiagnosticsJson(facade.NowMs(), facade.GetDisplayStats(),
                                   facade.GetSettings().rotation, parsed.request_id, true,
                                   out_buf, out_cap);
    case ParsedCmdKind::DISPLAY:
    {
      const auto res =
          ExecuteDisplayAction(parsed.action, facade, CommandSource::USB_CONSOLE);
      if (is_json)
        return FormatResultJson(parsed.request_id, res, facade.GetPowerSnapshot(), "",
                                out_buf, out_cap);
      return SafeSnprintfLen(
          std::snprintf(out_buf, out_cap, "rotate result=%s\n", ToString(res)), out_cap);
    }
    case ParsedCmdKind::BENCH_STATUS:
    {
      const auto d = facade.GetDisplayStats();
      const int n = std::snprintf(
          out_buf, out_cap,
          "uptime_ms=%u ready=%d mode=%u page=%u fps=%.1f frame_ms=%u frames=%u "
          "errors=%u last_error=%d failed_y=%d reset=%u left=%u right=%u "
          "ui_free=%u input_free=%u low=%x ticks_L_M_R_RST=%u,%u,%u,%u\n",
          static_cast<unsigned>(facade.NowMs()), d.ready, static_cast<unsigned>(d.mode),
          static_cast<unsigned>(d.page), static_cast<double>(d.fps),
          static_cast<unsigned>(d.frame_ms), static_cast<unsigned>(d.frames),
          static_cast<unsigned>(d.errors), d.last_error, d.failed_y,
          static_cast<unsigned>(d.reset_reason), static_cast<unsigned>(d.left_clicks),
          static_cast<unsigned>(d.right_clicks), static_cast<unsigned>(d.ui_stack_free),
          static_cast<unsigned>(d.input_stack_free), static_cast<unsigned>(d.low_mask),
          static_cast<unsigned>(d.low_samples[0]),
          static_cast<unsigned>(d.low_samples[1]),
          static_cast<unsigned>(d.low_samples[2]),
          static_cast<unsigned>(d.low_samples[3]));
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::BENCH_BEEP:
      facade.PostAlarmEvent({AlarmEventType::KEY_CLICK, facade.NowMs()});
      return SafeSnprintfLen(std::snprintf(out_buf, out_cap, "click queued\n"), out_cap);
    case ParsedCmdKind::BENCH_LCD:
      facade.PostUiEvent(
          {UiEventType::REINIT_DISPLAY, CommandSource::USB_CONSOLE, facade.NowMs()});
      return SafeSnprintfLen(std::snprintf(out_buf, out_cap, "lcd queued\n"), out_cap);
    case ParsedCmdKind::BENCH_PREV:
    case ParsedCmdKind::BENCH_NEXT:
    case ParsedCmdKind::BENCH_SET:
    {
      UiEvent ev{};
      ev.source = CommandSource::USB_CONSOLE;
      ev.timestamp_ms = facade.NowMs();
      ev.type = parsed.bench_toggle
                    ? UiEventType::TOGGLE_DIAGNOSTIC
                    : (parsed.bench_enable ? UiEventType::ENTER_DIAGNOSTIC
                                           : UiEventType::EXIT_DIAGNOSTIC);
      if (parsed.kind == ParsedCmdKind::BENCH_PREV ||
          parsed.kind == ParsedCmdKind::BENCH_NEXT)
      {
        ev.type = parsed.kind == ParsedCmdKind::BENCH_PREV ? UiEventType::PAGE_PREV
                                                           : UiEventType::PAGE_NEXT;
      }
      facade.PostUiEvent(ev);
      if (is_json)
      {
        const PowerSnapshot after = facade.GetPowerSnapshot();
        return FormatResultJson(parsed.request_id, CommandResult::OK, after, "", out_buf,
                                out_cap);
      }
      const int n = std::snprintf(out_buf, out_cap, "bench event queued\n");
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::WIFI_STATUS:
    {
      const NetStatus net = facade.GetNetStatus();
      if (is_json)
      {
        json::Writer out(out_buf, out_cap);
        out.Append(
            "{\"v\":%u,\"request_id\":%u,\"ok\":true,\"wifi_enabled\":%s,\"mode\":\"%s\","
            "\"ip\":\"%.15s\",",
            static_cast<unsigned>(APP_PROTOCOL_VERSION),
            static_cast<unsigned>(parsed.request_id), json::Bool(net.wifi_enabled),
            ToString(net.mode), net.ip);
        out.AppendNetwork(net);
        out.Append(",");
        out.AppendCredentials(facade.GetSettings());
        out.Append("}\n");
        return out.Size();
      }
      const int n = std::snprintf(
          out_buf, out_cap,
          "wifi enabled=%s mode=%s ip=%s mac=%s ch=%u http=%s espnow=%s remote=%s\n",
          net.wifi_enabled ? "1" : "0", ToString(net.mode), net.ip, net.mac,
          static_cast<unsigned>(net.channel), net.http_running ? "on" : "off",
          net.espnow_ready ? "on" : "off",
          net.remote.paired ? (net.remote.link_alive ? "linked" : "lost") : "unpaired");
      return SafeSnprintfLen(n, out_cap);
    }

    case ParsedCmdKind::PAIR_SET:
    {
      const CommandResult res =
          parsed.clear_peer ? ForgetPairedRemote(facade, CommandSource::USB_CONSOLE)
                            : facade.RequestEspNowPairing(parsed.pair_enable,
                                                          CommandSource::USB_CONSOLE);
      const PowerSnapshot after = facade.GetPowerSnapshot();
      if (is_json)
      {
        return FormatResultJson(parsed.request_id, res, after, "", out_buf, out_cap);
      }
      const int n = std::snprintf(out_buf, out_cap, "espnow pair=%s result=%s\n",
                                  parsed.pair_enable ? "on" : "off", ToString(res));
      return SafeSnprintfLen(n, out_cap);
    }

    default:
      return 0U;
  }
}

size_t UsbConsoleProcessor::PollStream(IAppFacade& facade, char* out_buf,
                                       size_t out_cap) noexcept
{
  if (stream_mode_ == StreamMode::OFF || out_buf == nullptr || out_cap == 0U)
  {
    return 0U;
  }
  const uint32_t now_ms = facade.NowMs();
  if ((now_ms - last_stream_ms_) < stream_interval_ms_)
  {
    return 0U;
  }
  last_stream_ms_ = now_ms;
  const PowerSnapshot snap = facade.GetPowerSnapshot();
  const NetStatus net = facade.GetNetStatus();
  if (stream_mode_ == StreamMode::JSON)
  {
    return FormatStatusJson(snap, net, 0U, out_buf, out_cap,
                            facade.GetSettings().rotation);
  }
  return FormatStatusHuman(snap, net, out_buf, out_cap);
}

#if POWER_METER_HAS_LIBXR_UART

UsbConsole::UsbConsole(LibXR::UART& uart, IAppFacade& facade) noexcept
    : uart_(uart), facade_(facade)
{
}

void UsbConsole::Start(uint32_t stack_bytes, LibXR::Thread::Priority priority)
{
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
  {
    return;
  }
  running_.store(true, std::memory_order_release);
  thread_.Create(this, TaskEntry, "usb_console", stack_bytes, priority);
}

void UsbConsole::ReleaseForFlash() noexcept
{
  released_for_flash_.store(true, std::memory_order_release);
}

void UsbConsole::Resume() noexcept
{
  released_for_flash_.store(false, std::memory_order_release);
}

void UsbConsole::TaskEntry(UsbConsole* self)
{
  if (self != nullptr)
  {
    self->RunLoop();
  }
}

void UsbConsole::RunLoop()
{
  uint8_t rx_chunk[64] = {};
  rate_limiter_.Reset(facade_.NowMs());

  while (running_.load(std::memory_order_acquire))
  {
    if (released_for_flash_.load(std::memory_order_acquire))
    {
      LibXR::Thread::Sleep(25);
      continue;
    }

    size_t avail = (uart_.read_port_ != nullptr) ? uart_.read_port_->Size() : 0U;
    if (avail > 0U)
    {
      const size_t to_read = (avail > sizeof(rx_chunk)) ? sizeof(rx_chunk) : avail;
      LibXR::ReadOperation op(rx_sem_, 5U);
      if (uart_.Read(LibXR::RawData(rx_chunk, to_read), op) == LibXR::ErrorCode::OK)
      {
        FeedBytes(rx_chunk, to_read);
      }
    }
    else
    {
      // Short bounded wait for the next byte so streaming and flash-release remain
      // responsive.
      uint8_t b = 0U;
      const uint32_t timeout_ms =
          processor_.GetStreamMode() != StreamMode::OFF ? 10U : 20U;
      LibXR::ReadOperation op(rx_sem_, timeout_ms);
      if (uart_.Read(LibXR::RawData(&b, 1U), op) == LibXR::ErrorCode::OK)
      {
        FeedBytes(&b, 1U);
      }
    }

    const size_t stream_len =
        processor_.PollStream(facade_, resp_buf_, sizeof(resp_buf_));
    if (stream_len > 0U)
    {
      WriteLine(resp_buf_, stream_len, true);
    }
  }
}

void UsbConsole::FeedBytes(const uint8_t* data, size_t len)
{
  for (size_t i = 0U; i < len; ++i)
  {
    const char ch = static_cast<char>(data[i]);
    if (ch == '\r' || ch == '\n')
    {
      if (line_overflow_)
      {
        static constexpr char kOverflowMsg[] = "ERR: line too long\n";
        WriteLine(kOverflowMsg, sizeof(kOverflowMsg) - 1U);
        line_len_ = 0U;
        line_overflow_ = false;
        continue;
      }
      if (line_len_ > 0U)
      {
        const size_t resp_len = processor_.ProcessLine(line_buf_, line_len_, facade_,
                                                       resp_buf_, sizeof(resp_buf_));
        if (resp_len > 0U)
        {
          WriteLine(resp_buf_, resp_len);
        }
        line_len_ = 0U;
      }
      continue;
    }

    if (ch == '\b' || ch == 0x7F)
    {
      if (!line_overflow_ && line_len_ > 0U)
      {
        --line_len_;
      }
      continue;
    }

    if (line_overflow_)
    {
      continue;
    }

    if (line_len_ < UsbConsoleProcessor::kMaxLineBytes)
    {
      line_buf_[line_len_++] = ch;
    }
    else
    {
      line_overflow_ = true;
    }
  }
}

void UsbConsole::WriteLine(const char* data, size_t len, bool stream)
{
  if (data == nullptr || len == 0U || released_for_flash_.load(std::memory_order_acquire))
  {
    return;
  }
  // Queue complete JSON lines. Reserve room for a reply even if the host
  // temporarily stops consuming telemetry. A partial line would break both.
  if (stream &&
      (uart_.write_port_->EmptySize() < len + UsbConsoleProcessor::kMaxResponseBytes ||
       !rate_limiter_.TryConsume(facade_.NowMs(), len)))
    return;
  LibXR::WriteOperation op;
  const LibXR::ConstRawData frame(data, len);
  const auto err = uart_.Write(frame, op);
  if (!stream && (err == LibXR::ErrorCode::FULL || err == LibXR::ErrorCode::BUSY))
  {
    LibXR::Thread::Sleep(2);
    (void)uart_.Write(frame, op);
  }
}

#endif  // POWER_METER_HAS_LIBXR_UART

}  // namespace power_meter::comms
