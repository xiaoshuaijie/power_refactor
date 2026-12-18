#include "settings_store.hpp"

#include <cstddef>
#include <cstring>

namespace power_meter
{

SettingsStore::SettingsStore(ISettingsBackend& backend, const SettingsStoreConfig& config)
    : backend_(backend), config_(config)
{
  if (config_.key_name == nullptr || config_.key_name[0] == '\0')
  {
    config_.key_name = "cfg_v1";
  }
  if (config_.board_variant == BoardVariant::UNKNOWN)
  {
    config_.board_variant = BoardVariant::NORMAL_INA226;
  }
  current_ = Canonicalize(MakeDefaultSettings(config_.board_variant));
  last_persisted_ = current_;
}

uint32_t SettingsStore::ComputeCrc32(const void* data, size_t len) noexcept
{
  const auto* bytes = static_cast<const uint8_t*>(data);
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < len; ++i)
  {
    crc ^= bytes[i];
    for (int bit = 0; bit < 8; ++bit)
    {
      if ((crc & 1U) != 0U)
      {
        crc = (crc >> 1U) ^ 0xEDB88320U;
      }
      else
      {
        crc >>= 1U;
      }
    }
  }
  return ~crc;
}

SettingsData SettingsStore::Canonicalize(const SettingsData& in) noexcept
{
  SettingsData out;
  std::memset(static_cast<void*>(&out), 0, sizeof(out));

  out.schema_version = in.schema_version;
  out.board_variant = in.board_variant;
  out.rotation = in.rotation;
  // Older records used OFF as the mode and did not retain the previous selection.
  out.wifi_mode = in.wifi_mode == WifiMode::OFF ? WifiMode::AP : in.wifi_mode;
  out.espnow_channel = in.espnow_channel;
  out.buzzer_muted = in.buzzer_muted;
  out.wifi_enabled = in.ActiveWifiMode() != WifiMode::OFF;
  out.allow_remote_enable = in.allow_remote_enable;
  out.allow_remote_fault_clear = in.allow_remote_fault_clear;
  out.remote_estop_lease_required = in.remote_estop_lease_required;
  out.espnow_paired = in.espnow_paired;
  std::memcpy(out.espnow_peer_mac, in.espnow_peer_mac, sizeof(out.espnow_peer_mac));
  std::memcpy(out.espnow_lmk, in.espnow_lmk, sizeof(out.espnow_lmk));

  out.protection.ocp_limit_a = in.protection.ocp_limit_a;
  out.protection.ovp_limit_v = in.protection.ovp_limit_v;
  out.protection.uvp_limit_v = in.protection.uvp_limit_v;
  out.protection.otp_die_limit_c = in.protection.otp_die_limit_c;
  out.protection.otp_ext_limit_c = in.protection.otp_ext_limit_c;
  out.protection.sensor_stale_timeout_ms = in.protection.sensor_stale_timeout_ms;
  out.protection.remote_lease_timeout_ms = in.protection.remote_lease_timeout_ms;
  out.protection.enable_min_interval_ms = in.protection.enable_min_interval_ms;
  out.protection.ocp_debounce_ms = in.protection.ocp_debounce_ms;
  out.protection.ovp_debounce_ms = in.protection.ovp_debounce_ms;
  out.protection.uvp_debounce_ms = in.protection.uvp_debounce_ms;
  out.protection.uvp_enabled = in.protection.uvp_enabled;

  out.calibration.shunt_gain = in.calibration.shunt_gain;
  out.calibration.current_offset_a = in.calibration.current_offset_a;
  out.calibration.voltage_gain = in.calibration.voltage_gain;
  out.calibration.voltage_offset_v = in.calibration.voltage_offset_v;

  // Copy strings up to NUL and leave trailing bytes deterministically zeroed.
  std::strncpy(out.wifi_ap_ssid, in.wifi_ap_ssid, sizeof(out.wifi_ap_ssid) - 1U);
  std::strncpy(out.wifi_ap_pass, in.wifi_ap_pass, sizeof(out.wifi_ap_pass) - 1U);
  std::strncpy(out.wifi_sta_ssid, in.wifi_sta_ssid, sizeof(out.wifi_sta_ssid) - 1U);
  std::strncpy(out.wifi_sta_pass, in.wifi_sta_pass, sizeof(out.wifi_sta_pass) - 1U);

  return out;
}

StoredSettingsRecord SettingsStore::BuildRecord(const SettingsData& data) noexcept
{
  StoredSettingsRecord rec;
  std::memset(static_cast<void*>(&rec), 0, sizeof(rec));
  rec.magic = RECORD_MAGIC;
  rec.schema_version = SETTINGS_SCHEMA_VERSION;
  rec.payload_size = static_cast<uint32_t>(sizeof(SettingsData));
  rec.data = Canonicalize(data);
  rec.crc32 = ComputeCrc32(&rec, offsetof(StoredSettingsRecord, crc32));
  return rec;
}

bool SettingsStore::ValidateRecord(const StoredSettingsRecord& rec,
                                   BoardVariant expected_board) noexcept
{
  if (rec.magic != RECORD_MAGIC)
  {
    return false;
  }
  if (rec.schema_version != SETTINGS_SCHEMA_VERSION)
  {
    return false;
  }
  if (rec.payload_size != static_cast<uint32_t>(sizeof(SettingsData)))
  {
    return false;
  }
  const uint32_t EXPECTED_CRC = ComputeCrc32(&rec, offsetof(StoredSettingsRecord, crc32));
  if (rec.crc32 != EXPECTED_CRC)
  {
    return false;
  }
  return SettingsData::IsValid(rec.data, expected_board);
}

bool SettingsStore::Load()
{
  StoredSettingsRecord rec;
  std::memset(static_cast<void*>(&rec), 0, sizeof(rec));

  if (backend_.ReadBlob(config_.key_name, &rec, sizeof(rec)) &&
      ValidateRecord(rec, config_.board_variant))
  {
    current_ = Canonicalize(rec.data);
    last_persisted_ = current_;
    has_persisted_ = true;
    dirty_ = false;
    used_defaults_on_load_ = false;
    return true;
  }

  current_ = Canonicalize(MakeDefaultSettings(config_.board_variant));
  last_persisted_ = current_;
  has_persisted_ = false;
  dirty_ = false;
  used_defaults_on_load_ = true;
  return false;
}

bool SettingsStore::UpdateAndScheduleSave(const SettingsData& next, uint32_t now_ms)
{
  SettingsData candidate = Canonicalize(next);
  candidate.schema_version = SETTINGS_SCHEMA_VERSION;
  candidate.board_variant = config_.board_variant;

  if (!SettingsData::IsValid(candidate, config_.board_variant))
  {
    return false;
  }

  current_ = candidate;

  if (has_persisted_ &&
      std::memcmp(&current_, &last_persisted_, sizeof(SettingsData)) == 0)
  {
    dirty_ = false;
    return true;
  }

  dirty_ = true;
  // A power cycle immediately after a network change must use the new credentials
  // and mode. Radio retries and repeated identical commands never write flash.
  const bool wifi_changed =
      current_.wifi_enabled != last_persisted_.wifi_enabled ||
      current_.wifi_mode != last_persisted_.wifi_mode ||
      std::strcmp(current_.wifi_ap_ssid, last_persisted_.wifi_ap_ssid) != 0 ||
      std::strcmp(current_.wifi_ap_pass, last_persisted_.wifi_ap_pass) != 0 ||
      std::strcmp(current_.wifi_sta_ssid, last_persisted_.wifi_sta_ssid) != 0 ||
      std::strcmp(current_.wifi_sta_pass, last_persisted_.wifi_sta_pass) != 0;
  // A successful calibration acknowledgement must survive an immediate USB reset.
  const bool calibration_changed =
      std::memcmp(&current_.calibration, &last_persisted_.calibration,
                  sizeof(CalibrationData)) != 0;
  if (!has_persisted_ || wifi_changed || calibration_changed ||
      config_.min_save_interval_ms == 0U ||
      (now_ms - last_save_ms_) >= config_.min_save_interval_ms)
  {
    return CommitNow(now_ms);
  }
  return true;
}

bool SettingsStore::FlushIfDue(uint32_t now_ms)
{
  if (!dirty_)
  {
    return true;
  }
  if (has_persisted_ && config_.min_save_interval_ms > 0U &&
      (now_ms - last_save_ms_) < config_.min_save_interval_ms)
  {
    return false;
  }
  return CommitNow(now_ms);
}

bool SettingsStore::ForceSave(uint32_t now_ms) { return CommitNow(now_ms); }

bool SettingsStore::ResetToDefaults(uint32_t now_ms)
{
  current_ = Canonicalize(MakeDefaultSettings(config_.board_variant));
  dirty_ = true;
  return CommitNow(now_ms);
}

bool SettingsStore::CommitNow(uint32_t now_ms)
{
  const StoredSettingsRecord REC = BuildRecord(current_);
  if (!backend_.WriteBlob(config_.key_name, &REC, sizeof(REC)))
  {
    return false;
  }
  last_persisted_ = current_;
  has_persisted_ = true;
  dirty_ = false;
  last_save_ms_ = now_ms;
  ++write_count_;
  return true;
}

}  // namespace power_meter
