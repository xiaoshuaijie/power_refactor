#include "sensor_adapter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace power_meter
{

SensorAdapter::SensorAdapter(const SensorAdapterConfig& config) : config_(config)
{
  if (config_.max_integration_gap_ms == 0U)
  {
    config_.max_integration_gap_ms = 500U;
  }
  if (config_.waveform_bucket_span_ms == 0U)
  {
    config_.waveform_bucket_span_ms = 100U;
  }
  if (config_.rate_window_ms == 0U)
  {
    config_.rate_window_ms = 1000U;
  }
  calibration_snapshot_.Store(calibration_);
  PublishWaveformSnapshot();
}

bool SensorAdapter::SetCalibration(const CalibrationData& cal)
{
  if (!CalibrationData::IsValid(cal))
  {
    return false;
  }
  calibration_ = cal;
  calibration_snapshot_.Store(calibration_);
  // Rebuild integration baseline whenever calibration changes.
  has_prev_valid_ = false;
  return true;
}

CalibrationData SensorAdapter::GetCalibration() const
{
  return calibration_snapshot_.Get();
}

void SensorAdapter::RecordPoll(uint32_t now_ms)
{
  UpdateRateWindow(now_ms, true, false);
  energy_snapshot_.Store(energy_);
}

MeterSample SensorAdapter::ProcessReading(const RawSensorReading& raw)
{
  MeterSample out{};
  out.timestamp_ms = raw.timestamp_ms;
  out.source = raw.source;
  out.seq = valid_seq_;

  const bool RAW_FINITE = std::isfinite(raw.bus_voltage_v) &&
                          std::isfinite(raw.shunt_voltage_v) &&
                          std::isfinite(raw.current_a) &&
                          (!raw.has_die_temp || std::isfinite(raw.die_temp_c));

  if (!raw.valid || !RAW_FINITE)
  {
    out.valid = false;
    has_prev_valid_ = false;
    sample_snapshot_.Store(out);
    energy_snapshot_.Store(energy_);
    return out;
  }

  const float CAL_BUS_V =
      raw.bus_voltage_v * calibration_.voltage_gain + calibration_.voltage_offset_v;
  const float CAL_CURRENT_A =
      raw.current_a * calibration_.shunt_gain + calibration_.current_offset_a;
  const float CAL_POWER_W = CAL_BUS_V * CAL_CURRENT_A;

  if (!std::isfinite(CAL_BUS_V) || !std::isfinite(CAL_CURRENT_A) ||
      !std::isfinite(CAL_POWER_W))
  {
    out.valid = false;
    has_prev_valid_ = false;
    sample_snapshot_.Store(out);
    energy_snapshot_.Store(energy_);
    return out;
  }

  ++valid_seq_;
  out.seq = valid_seq_;
  out.bus_voltage_v = CAL_BUS_V;
  out.shunt_voltage_v = raw.shunt_voltage_v;
  out.current_a = CAL_CURRENT_A;
  out.power_w = CAL_POWER_W;
  out.has_die_temp = raw.has_die_temp;
  out.die_temp_c = raw.has_die_temp ? raw.die_temp_c : 0.0f;
  out.has_ext_temp = false;
  out.ext_temp_c = 0.0f;
  out.valid = true;

  // Double-precision trapezoidal mAh/mWh integration across contiguous valid samples.
  if (has_prev_valid_)
  {
    const uint32_t PREV_TS = last_valid_timestamp_ms_.load(std::memory_order_relaxed);
    const uint32_t DT_MS = raw.timestamp_ms - PREV_TS;
    if (DT_MS > 0U && DT_MS <= config_.max_integration_gap_ms)
    {
      const double AVG_CURRENT_A = 0.5 * (static_cast<double>(prev_current_a_) +
                                          static_cast<double>(CAL_CURRENT_A));
      const double AVG_POWER_W =
          0.5 * (static_cast<double>(prev_power_w_) + static_cast<double>(CAL_POWER_W));
      const double HOURS_SCALE = static_cast<double>(DT_MS) / 3600.0;
      energy_.mah += AVG_CURRENT_A * HOURS_SCALE;
      energy_.mwh += AVG_POWER_W * HOURS_SCALE;
      energy_.active_runtime_ms += DT_MS;
    }
    // If DT_MS == 0 or DT_MS > max_integration_gap_ms, silently rebuild baseline.
  }

  last_valid_timestamp_ms_.store(raw.timestamp_ms, std::memory_order_release);
  has_ever_valid_.store(true, std::memory_order_release);
  has_prev_valid_ = true;
  prev_current_a_ = CAL_CURRENT_A;
  prev_power_w_ = CAL_POWER_W;

  // Update peak statistics.
  energy_.valid_samples = valid_seq_;
  if (CAL_BUS_V > energy_.peak_voltage_v)
  {
    energy_.peak_voltage_v = CAL_BUS_V;
  }
  const float ABS_CURRENT = std::fabs(CAL_CURRENT_A);
  if (ABS_CURRENT > energy_.peak_current_a)
  {
    energy_.peak_current_a = ABS_CURRENT;
  }
  const float ABS_POWER = std::fabs(CAL_POWER_W);
  if (ABS_POWER > energy_.peak_power_w)
  {
    energy_.peak_power_w = ABS_POWER;
  }

  UpdateRateWindow(raw.timestamp_ms, false, true);
  PushWaveformSample(out);

  sample_snapshot_.Store(out);
  energy_snapshot_.Store(energy_);
  return out;
}

MeterSample SensorAdapter::IngestIna226(float bus_voltage_v, float shunt_voltage_v,
                                        float current_a, uint32_t timestamp_ms,
                                        bool valid)
{
  RawSensorReading raw{};
  raw.bus_voltage_v = bus_voltage_v;
  raw.shunt_voltage_v = shunt_voltage_v;
  raw.current_a = current_a;
  raw.has_die_temp = false;
  raw.timestamp_ms = timestamp_ms;
  raw.valid = valid;
  raw.source = SensorType::INA226;
  return ProcessReading(raw);
}

MeterSample SensorAdapter::IngestIna228(float bus_voltage_v, float shunt_voltage_v,
                                        float current_a, float die_temp_c,
                                        uint32_t timestamp_ms, bool valid,
                                        bool has_die_temp)
{
  RawSensorReading raw{};
  raw.bus_voltage_v = bus_voltage_v;
  raw.shunt_voltage_v = shunt_voltage_v;
  raw.current_a = current_a;
  raw.die_temp_c = die_temp_c;
  raw.has_die_temp = has_die_temp;
  raw.timestamp_ms = timestamp_ms;
  raw.valid = valid;
  raw.source = SensorType::INA228;
  return ProcessReading(raw);
}

void SensorAdapter::ResetEnergy()
{
  energy_.mah = 0.0;
  energy_.mwh = 0.0;
  energy_.peak_voltage_v = 0.0f;
  energy_.peak_current_a = 0.0f;
  energy_.peak_power_w = 0.0f;
  energy_.active_runtime_ms = 0U;
  has_prev_valid_ = false;
  energy_snapshot_.Store(energy_);
}

void SensorAdapter::ResetWaveform()
{
  ring_head_ = 0U;
  ring_count_ = 0U;
  for (size_t i = 0; i < WAVEFORM_BUCKET_COUNT; ++i)
  {
    ring_[i] = WaveformBucket{};
  }
  ++waveform_seq_;
  PublishWaveformSnapshot();
}

uint32_t SensorAdapter::GetSampleAgeMs(uint32_t now_ms) const
{
  if (!has_ever_valid_.load(std::memory_order_acquire))
  {
    return std::numeric_limits<uint32_t>::max();
  }
  return now_ms - last_valid_timestamp_ms_.load(std::memory_order_acquire);
}

bool SensorAdapter::IsStale(uint32_t now_ms, uint32_t timeout_ms) const
{
  if (!has_ever_valid_.load(std::memory_order_acquire))
  {
    return true;
  }
  return (now_ms - last_valid_timestamp_ms_.load(std::memory_order_acquire)) > timeout_ms;
}

MeterSample SensorAdapter::GetLatestSample() const { return sample_snapshot_.Get(); }

EnergyStats SensorAdapter::GetEnergyStats() const { return energy_snapshot_.Get(); }

void SensorAdapter::GetWaveformSnapshot(WaveformSnapshot& out) const noexcept
{
  (void)waveform_snapshot_.Load(out);
}

void SensorAdapter::UpdateRateWindow(uint32_t now_ms, bool is_poll, bool is_valid_sample)
{
  if (!rate_window_init_)
  {
    rate_window_init_ = true;
    rate_window_start_ms_ = now_ms;
  }

  if (is_poll)
  {
    ++window_poll_count_;
  }
  if (is_valid_sample)
  {
    ++window_valid_count_;
  }

  const uint32_t ELAPSED_MS = now_ms - rate_window_start_ms_;
  if (ELAPSED_MS >= config_.rate_window_ms)
  {
    const float SCALE = 1000.0f / static_cast<float>(ELAPSED_MS);
    energy_.poll_hz = static_cast<float>(window_poll_count_) * SCALE;
    energy_.effective_sample_hz = static_cast<float>(window_valid_count_) * SCALE;
    window_poll_count_ = 0U;
    window_valid_count_ = 0U;
    rate_window_start_ms_ = now_ms;
  }
}

void SensorAdapter::PushWaveformSample(const MeterSample& sample)
{
  if (ring_count_ == 0U)
  {
    ring_head_ = 0U;
    ring_count_ = 1U;
    WaveformBucket& b = ring_[ring_head_];
    b.min_current_a = sample.current_a;
    b.max_current_a = sample.current_a;
    b.min_voltage_v = sample.bus_voltage_v;
    b.max_voltage_v = sample.bus_voltage_v;
    b.min_power_w = sample.power_w;
    b.max_power_w = sample.power_w;
    b.timestamp_ms = sample.timestamp_ms;
    b.sample_count = 1U;
    b.valid = true;
  }
  else
  {
    WaveformBucket& cur = ring_[ring_head_];
    const uint32_t ELAPSED = sample.timestamp_ms - cur.timestamp_ms;
    if (ELAPSED < config_.waveform_bucket_span_ms)
    {
      cur.min_current_a = std::min(cur.min_current_a, sample.current_a);
      cur.max_current_a = std::max(cur.max_current_a, sample.current_a);
      cur.min_voltage_v = std::min(cur.min_voltage_v, sample.bus_voltage_v);
      cur.max_voltage_v = std::max(cur.max_voltage_v, sample.bus_voltage_v);
      cur.min_power_w = std::min(cur.min_power_w, sample.power_w);
      cur.max_power_w = std::max(cur.max_power_w, sample.power_w);
      if (cur.sample_count < std::numeric_limits<uint16_t>::max())
      {
        ++cur.sample_count;
      }
    }
    else
    {
      ring_head_ = (ring_head_ + 1U) % WAVEFORM_BUCKET_COUNT;
      if (ring_count_ < WAVEFORM_BUCKET_COUNT)
      {
        ++ring_count_;
      }
      WaveformBucket& next = ring_[ring_head_];
      next.min_current_a = sample.current_a;
      next.max_current_a = sample.current_a;
      next.min_voltage_v = sample.bus_voltage_v;
      next.max_voltage_v = sample.bus_voltage_v;
      next.min_power_w = sample.power_w;
      next.max_power_w = sample.power_w;
      next.timestamp_ms = sample.timestamp_ms;
      next.sample_count = 1U;
      next.valid = true;
    }
  }

  ++waveform_seq_;
  PublishWaveformSnapshot();
}

void SensorAdapter::PublishWaveformSnapshot()
{
  staging_waveform_.count = ring_count_;
  staging_waveform_.bucket_span_ms = config_.waveform_bucket_span_ms;
  staging_waveform_.seq = waveform_seq_;

  if (ring_count_ > 0U)
  {
    const size_t OLDEST =
        (ring_head_ + 1U + WAVEFORM_BUCKET_COUNT - ring_count_) % WAVEFORM_BUCKET_COUNT;
    for (uint16_t i = 0U; i < ring_count_; ++i)
    {
      staging_waveform_.buckets[i] = ring_[(OLDEST + i) % WAVEFORM_BUCKET_COUNT];
    }
  }
  waveform_snapshot_.Store(staging_waveform_);
}

}  // namespace power_meter
