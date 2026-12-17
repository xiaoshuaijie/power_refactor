#include <cmath>
#include <cstdint>
#include <limits>

#include "sensor_adapter.hpp"
#include "test_harness.hpp"

namespace
{

using namespace power_meter;

void TestCalibrationGainOffsetAndValidation()
{
  SensorAdapter adapter;

  // Reject NaN, Inf, zero, negative, and out-of-range calibration values
  CalibrationData bad{};
  bad.shunt_gain = 0.0f;
  EXPECT_FALSE(adapter.SetCalibration(bad));
  bad.shunt_gain = -1.0f;
  EXPECT_FALSE(adapter.SetCalibration(bad));
  bad.shunt_gain = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(adapter.SetCalibration(bad));
  bad.shunt_gain = std::numeric_limits<float>::infinity();
  EXPECT_FALSE(adapter.SetCalibration(bad));

  bad = CalibrationData{};
  bad.voltage_gain = 0.0f;
  EXPECT_FALSE(adapter.SetCalibration(bad));
  bad.voltage_gain = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(adapter.SetCalibration(bad));

  bad = CalibrationData{};
  bad.current_offset_a = std::numeric_limits<float>::infinity();
  EXPECT_FALSE(adapter.SetCalibration(bad));

  // Default calibration must remain unchanged after rejected updates
  const CalibrationData orig = adapter.GetCalibration();
  EXPECT_NEAR(orig.shunt_gain, 1.0, 1e-6);
  EXPECT_NEAR(orig.voltage_gain, 1.0, 1e-6);

  // Valid calibration: V = raw_v * 1.02 - 0.1, I = raw_i * 0.98 + 0.05
  CalibrationData cal{};
  cal.voltage_gain = 1.02f;
  cal.voltage_offset_v = -0.1f;
  cal.shunt_gain = 0.98f;
  cal.current_offset_a = 0.05f;
  EXPECT_TRUE(adapter.SetCalibration(cal));

  const MeterSample s = adapter.IngestIna226(20.0f, 0.020f, 10.0f, 100U, true);
  EXPECT_TRUE(s.valid);
  EXPECT_EQ(s.seq, 1U);
  EXPECT_EQ(s.source, SensorType::INA226);
  EXPECT_FALSE(s.has_die_temp);
  EXPECT_NEAR(s.bus_voltage_v, 20.3, 1e-4);
  EXPECT_NEAR(s.current_a, 9.85, 1e-4);
  EXPECT_NEAR(s.power_w, 20.3 * 9.85, 1e-3);

  // Signed negative current -> signed negative power, positive peak magnitudes
  const MeterSample neg = adapter.IngestIna228(24.0f, -0.005f, -10.0f, 36.5f, 110U, true);
  EXPECT_TRUE(neg.valid);
  EXPECT_EQ(neg.seq, 2U);
  EXPECT_EQ(neg.source, SensorType::INA228);
  EXPECT_TRUE(neg.has_die_temp);
  EXPECT_NEAR(neg.die_temp_c, 36.5, 1e-4);
  const double exp_v = 24.0 * 1.02 - 0.1;
  const double exp_i = -10.0 * 0.98 + 0.05;
  EXPECT_NEAR(neg.bus_voltage_v, exp_v, 1e-4);
  EXPECT_NEAR(neg.current_a, exp_i, 1e-4);
  EXPECT_NEAR(neg.power_w, exp_v * exp_i, 1e-2);
  EXPECT_TRUE(neg.power_w < 0.0f);

  const EnergyStats stats = adapter.GetEnergyStats();
  EXPECT_NEAR(stats.peak_voltage_v, exp_v, 1e-4);
  EXPECT_NEAR(stats.peak_current_a, 9.85, 1e-4);
  EXPECT_NEAR(stats.peak_power_w, std::fabs(exp_v * exp_i), 1e-2);
}

void TestRejectNonFiniteRawReadingsAndInvalidSamples()
{
  SensorAdapter adapter;
  EXPECT_EQ(adapter.GetSampleAgeMs(100U), std::numeric_limits<uint32_t>::max());
  EXPECT_TRUE(adapter.IsStale(100U, 250U));

  // NaN voltage
  const MeterSample s1 = adapter.IngestIna226(std::numeric_limits<float>::quiet_NaN(),
                                              0.0f, 1.0f, 10U, true);
  EXPECT_FALSE(s1.valid);
  EXPECT_EQ(s1.seq, 0U);
  EXPECT_TRUE(adapter.IsStale(10U, 250U));

  // Inf current
  const MeterSample s2 = adapter.IngestIna226(
      12.0f, 0.0f, std::numeric_limits<float>::infinity(), 20U, true);
  EXPECT_FALSE(s2.valid);
  EXPECT_EQ(s2.seq, 0U);

  // NaN die temp when has_die_temp=true
  const MeterSample s3 = adapter.IngestIna228(
      12.0f, 0.0f, 1.0f, std::numeric_limits<float>::quiet_NaN(), 30U, true);
  EXPECT_FALSE(s3.valid);
  EXPECT_EQ(s3.seq, 0U);

  // Valid sample accepted
  const MeterSample ok = adapter.IngestIna226(12.0f, 0.002f, 2.0f, 100U, true);
  EXPECT_TRUE(ok.valid);
  EXPECT_EQ(ok.seq, 1U);
  EXPECT_EQ(adapter.GetSampleAgeMs(250U), 150U);
  EXPECT_FALSE(adapter.IsStale(350U, 250U));
  EXPECT_TRUE(adapter.IsStale(351U, 250U));

  // Invalid sample does not advance valid_seq_ or refresh last_valid_timestamp_ms_
  const MeterSample bad = adapter.IngestIna226(12.0f, 0.002f, 2.0f, 200U, false);
  EXPECT_FALSE(bad.valid);
  EXPECT_EQ(bad.seq, 1U);
  EXPECT_EQ(adapter.GetSampleAgeMs(360U), 260U);
  EXPECT_TRUE(adapter.IsStale(360U, 250U));
}

void TestDoublePrecisionTrapezoidalIntegrationLongRun()
{
  SensorAdapterConfig cfg{};
  cfg.max_integration_gap_ms = 500U;
  cfg.waveform_bucket_span_ms = 1000U;
  SensorAdapter adapter(cfg);

  // 1. Trapezoidal check on linear ramp: I(0)=0 A, I(100ms)=10 A at V=20 V
  //    Average I = 5 A over 100 ms -> 5 * 100 / 3600 mAh
  //    Average P = 100 W over 100 ms -> 100 * 100 / 3600 mWh
  (void)adapter.IngestIna226(20.0f, 0.0f, 0.0f, 0U, true);
  (void)adapter.IngestIna226(20.0f, 0.02f, 10.0f, 100U, true);
  const EnergyStats ramp = adapter.GetEnergyStats();
  EXPECT_NEAR(ramp.mah, 5.0 * 100.0 / 3600.0, 1e-9);
  EXPECT_NEAR(ramp.mwh, 100.0 * 100.0 / 3600.0, 1e-9);
  EXPECT_EQ(ramp.active_runtime_ms, 100U);

  // 2. Long-run precision test: 360,000 steps of 10 ms (1 full hour) at 1.0 A, 24.0 V.
  //    In float32, accumulating 1/360 mAh 360,000 times suffers severe rounding loss;
  //    in double, error stays well below 1e-6 mAh / 1e-5 mWh.
  adapter.ResetEnergy();
  uint32_t ts = 1000U;
  (void)adapter.IngestIna226(24.0f, 0.002f, 1.0f, ts, true);
  for (uint32_t i = 0U; i < 360000U; ++i)
  {
    ts += 10U;
    (void)adapter.IngestIna226(24.0f, 0.002f, 1.0f, ts, true);
  }
  const EnergyStats hour = adapter.GetEnergyStats();
  EXPECT_NEAR(hour.mah, 1000.0, 1e-6);
  EXPECT_NEAR(hour.mwh, 24000.0, 1e-5);
  EXPECT_EQ(hour.active_runtime_ms, 3600000U);

  // Add a tiny current pulse (0.01 A for 10 ms = 2.777778e-5 mAh) on top of 1000 mAh
  // to verify no float absorption.
  const double before_mah = hour.mah;
  ts += 10U;
  (void)adapter.IngestIna226(24.0f, 0.00002f, 0.01f, ts, true);
  const EnergyStats after = adapter.GetEnergyStats();
  const double expected_delta_mah = 0.5 * (1.0 + 0.01) * (10.0 / 3600.0);
  EXPECT_NEAR(after.mah - before_mah, expected_delta_mah, 1e-9);
}

void TestGapStalenessCalibrationResetAndWraparound()
{
  SensorAdapterConfig cfg{};
  cfg.max_integration_gap_ms = 200U;
  SensorAdapter adapter(cfg);

  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1000U, true);
  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1100U, true);
  const double after_100ms = adapter.GetEnergyStats().mah;
  EXPECT_NEAR(after_100ms, 10.0 * 100.0 / 3600.0, 1e-9);

  // Gap of 500 ms (> 200 ms) must NOT integrate across the gap
  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1600U, true);
  EXPECT_NEAR(adapter.GetEnergyStats().mah, after_100ms, 1e-12);

  // Next contiguous sample resumes integrating cleanly
  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1700U, true);
  EXPECT_NEAR(adapter.GetEnergyStats().mah, 2.0 * after_100ms, 1e-9);

  // Changing calibration must rebuild baseline (no integration across cal change)
  CalibrationData cal{};
  cal.shunt_gain = 1.05f;
  EXPECT_TRUE(adapter.SetCalibration(cal));
  const double before_cal_sample = adapter.GetEnergyStats().mah;
  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1800U, true);
  EXPECT_NEAR(adapter.GetEnergyStats().mah, before_cal_sample, 1e-12);

  // Invalid reading breaks baseline so reconnect does not produce an energy spike
  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1850U, false);
  (void)adapter.IngestIna226(10.0f, 0.0f, 10.0f, 1900U, true);
  EXPECT_NEAR(adapter.GetEnergyStats().mah, before_cal_sample, 1e-12);

  // uint32_t timestamp wraparound handled cleanly
  adapter.ResetEnergy();
  adapter.SetCalibration(CalibrationData{});
  const uint32_t t_pre = 0xFFFFFFE0U;
  const uint32_t t_post = t_pre + 100U;  // wraps past 0
  (void)adapter.IngestIna226(12.0f, 0.0f, 3.6f, t_pre, true);
  (void)adapter.IngestIna226(12.0f, 0.0f, 3.6f, t_post, true);
  EXPECT_NEAR(adapter.GetEnergyStats().mah, 0.1, 1e-6);
  EXPECT_EQ(adapter.GetSampleAgeMs(t_post + 50U), 50U);
  EXPECT_FALSE(adapter.IsStale(t_post + 250U, 250U));
  EXPECT_TRUE(adapter.IsStale(t_post + 251U, 250U));
}

void TestWaveformMinMaxBucketPreservationAndRates()
{
  SensorAdapterConfig cfg{};
  cfg.waveform_bucket_span_ms = 100U;
  cfg.rate_window_ms = 1000U;
  SensorAdapter adapter(cfg);

  // Inject a sharp transient spike inside bucket 0 (t=0..90ms)
  (void)adapter.IngestIna226(24.0f, 0.0f, 1.0f, 0U, true);
  (void)adapter.IngestIna226(24.5f, 0.0f, 18.5f, 20U, true);  // high spike
  (void)adapter.IngestIna226(23.5f, 0.0f, -2.5f, 40U, true);  // negative dip
  (void)adapter.IngestIna226(24.0f, 0.0f, 1.2f, 80U, true);

  WaveformSnapshot wf{};
  adapter.GetWaveformSnapshot(wf);
  EXPECT_EQ(wf.count, 1U);
  EXPECT_TRUE(wf.buckets[0].valid);
  EXPECT_EQ(wf.buckets[0].sample_count, 4U);
  EXPECT_NEAR(wf.buckets[0].min_current_a, -2.5, 1e-5);
  EXPECT_NEAR(wf.buckets[0].max_current_a, 18.5, 1e-5);
  EXPECT_NEAR(wf.buckets[0].min_voltage_v, 23.5, 1e-5);
  EXPECT_NEAR(wf.buckets[0].max_voltage_v, 24.5, 1e-5);

  // Fill > WAVEFORM_BUCKET_COUNT buckets to verify chronological ring wraparound
  for (uint32_t b = 1U; b <= WAVEFORM_BUCKET_COUNT + 15U; ++b)
  {
    const uint32_t t = b * 100U;
    (void)adapter.IngestIna226(24.0f, 0.0f, static_cast<float>(b), t, true);
  }
  adapter.GetWaveformSnapshot(wf);
  EXPECT_EQ(wf.count, WAVEFORM_BUCKET_COUNT);
  for (uint16_t i = 1U; i < wf.count; ++i)
  {
    EXPECT_TRUE(wf.buckets[i].timestamp_ms > wf.buckets[i - 1U].timestamp_ms);
    EXPECT_NEAR(wf.buckets[i].max_current_a - wf.buckets[i - 1U].max_current_a, 1.0,
                1e-4);
  }

  // Separate poll rate vs effective valid sample rate
  SensorAdapter rate_adapter(cfg);
  for (uint32_t t = 0U; t <= 1000U; t += 10U)
  {
    rate_adapter.RecordPoll(t);
    if ((t % 20U) == 0U && t > 0U)
    {
      (void)rate_adapter.IngestIna226(12.0f, 0.0f, 1.0f, t, true);
    }
  }
  const EnergyStats rs = rate_adapter.GetEnergyStats();
  EXPECT_TRUE(rs.poll_hz > rs.effective_sample_hz);
  EXPECT_NEAR(rs.poll_hz, 101.0, 5.0);
  EXPECT_NEAR(rs.effective_sample_hz, 50.0, 5.0);
}

}  // namespace

int main()
{
  RUN_TEST(TestCalibrationGainOffsetAndValidation);
  RUN_TEST(TestRejectNonFiniteRawReadingsAndInvalidSamples);
  RUN_TEST(TestDoublePrecisionTrapezoidalIntegrationLongRun);
  RUN_TEST(TestGapStalenessCalibrationResetAndWraparound);
  RUN_TEST(TestWaveformMinMaxBucketPreservationAndRates);
  return test_harness::Finish("sensor_adapter");
}
