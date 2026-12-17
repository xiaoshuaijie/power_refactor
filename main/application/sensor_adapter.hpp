#pragma once

#include <cstdint>

#include "app_types.hpp"

namespace power_meter
{

/**
 * @brief 原始传感器读数（屏蔽 INA226 / INA228 驱动头文件差异）。
 *        Raw sensor reading decoupling SensorAdapter from INA226/INA228 headers.
 */
struct RawSensorReading
{
  float bus_voltage_v = 0.0f;
  float shunt_voltage_v = 0.0f;
  float current_a = 0.0f;
  float die_temp_c = 0.0f;
  bool has_die_temp = false;
  uint32_t timestamp_ms = 0U;
  bool valid = false;
  SensorType source = SensorType::NONE;
};

/**
 * @brief SensorAdapter 配置参数 / Configuration for SensorAdapter.
 */
struct SensorAdapterConfig
{
  uint32_t max_integration_gap_ms = 500U;   ///< 超过此间隔视为断档并重建积分基线
  uint32_t waveform_bucket_span_ms = 100U;  ///< 单个极值波形桶的时间跨度 (ms)
  uint32_t rate_window_ms = 1000U;          ///< 轮询率与有效采样率统计窗口 (ms)
};

/**
 * @brief
 * 统一传感器适配层：施加运行时校准、双精度梯形积分、极值波形降采样与过期/速率统计。
 *        Unified sensor adapter: applies runtime calibration, double-precision
 *        trapezoidal mAh/mWh integration, min/max waveform downsampling, and
 *        staleness/rate telemetry.
 *
 * 校准公式 / Calibration formula:
 * - bus_voltage_v = raw.bus_voltage_v * cal.voltage_gain + cal.voltage_offset_v
 * - current_a     = raw.current_a * cal.shunt_gain + cal.current_offset_a
 * - power_w       = bus_voltage_v * current_a  (signed)
 *
 * @note 需在单一传感器生产者上下文中调用 ProcessReading() / RecordPoll()；
 *       快照读取接口可由其他低优先级任务并发无锁调用。
 */
class SensorAdapter
{
 public:
  explicit SensorAdapter(const SensorAdapterConfig& config = SensorAdapterConfig{});

  /// @brief 更新运行时校准参数；拒绝非有限值或零增益，成功时重建积分基线。
  ///        Update runtime calibration; rejects NaN/Inf/zero gain and resets baseline.
  bool SetCalibration(const CalibrationData& cal);

  /// @brief 获取当前生效的校准参数 / Get active calibration parameters.
  CalibrationData GetCalibration() const;

  /// @brief 记录一次传感器轮询（含 EMPTY 未就绪轮询），与有效采样率分开统计。
  ///        Record a sensor poll attempt (including EMPTY) separately from valid rate.
  void RecordPoll(uint32_t now_ms);

  /// @brief 处理一次原始传感器读数，输出统一校准后的 MeterSample 并更新统计与波形。
  ///        Process one raw reading, updating integration, peaks, rates, and waveform.
  MeterSample ProcessReading(const RawSensorReading& raw);

  /// @brief INA226 读数便捷入口 / Convenience entry point for INA226 samples.
  MeterSample IngestIna226(float bus_voltage_v, float shunt_voltage_v, float current_a,
                           uint32_t timestamp_ms, bool valid);

  /// @brief INA228 读数便捷入口 / Convenience entry point for INA228 samples.
  MeterSample IngestIna228(float bus_voltage_v, float shunt_voltage_v, float current_a,
                           float die_temp_c, uint32_t timestamp_ms, bool valid,
                           bool has_die_temp = true);

  /// @brief 清零双精度电量累计与峰值统计并重建积分基线。
  ///        Reset mAh/mWh accumulators and peak values, rebuilding integration baseline.
  void ResetEnergy();

  /// @brief 清空极值波形环形缓冲 / Clear the downsampled min/max waveform ring buffer.
  void ResetWaveform();

  /// @brief 查询最近一次有效样本距今毫秒数；从未收到有效样本返回 UINT32_MAX。
  ///        Return age of latest valid sample in ms, or UINT32_MAX if none received.
  uint32_t GetSampleAgeMs(uint32_t now_ms) const;

  /// @brief 判断有效样本是否已超过过期阈值 / Check whether valid sample is stale.
  bool IsStale(uint32_t now_ms, uint32_t timeout_ms) const;

  /// @brief 读取最新样本快照（线程安全无锁）/ Lock-free read of latest MeterSample.
  MeterSample GetLatestSample() const;

  /// @brief 读取最新电量与速率统计（线程安全无锁）/ Lock-free read of EnergyStats.
  EnergyStats GetEnergyStats() const;

  /// @brief 读取按时间升序排列的极值波形快照到调用方缓冲（线程安全无锁，零大栈拷贝）。
  ///        Lock-free stack-safe copy of chronological min/max WaveformSnapshot.
  void GetWaveformSnapshot(WaveformSnapshot& out) const noexcept;

 private:
  void UpdateRateWindow(uint32_t now_ms, bool is_poll, bool is_valid_sample);
  void PushWaveformSample(const MeterSample& sample);
  void PublishWaveformSnapshot();

  SensorAdapterConfig config_{};
  CalibrationData calibration_{};

  uint32_t valid_seq_ = 0U;
  std::atomic<bool> has_ever_valid_{false};
  bool has_prev_valid_ = false;
  std::atomic<uint32_t> last_valid_timestamp_ms_{0U};
  float prev_current_a_ = 0.0f;
  float prev_power_w_ = 0.0f;

  EnergyStats energy_{};

  // Rate tracking window state.
  bool rate_window_init_ = false;
  uint32_t rate_window_start_ms_ = 0U;
  uint32_t window_poll_count_ = 0U;
  uint32_t window_valid_count_ = 0U;

  // Min/max waveform circular buffer and zero-stack staging buffer (single producer).
  WaveformBucket ring_[WAVEFORM_BUCKET_COUNT] = {};
  WaveformSnapshot staging_waveform_{};
  size_t ring_head_ = 0U;
  uint16_t ring_count_ = 0U;
  uint32_t waveform_seq_ = 0U;

  // Thread-safe snapshots for concurrent consumers.
  LatestSnapshot<MeterSample> sample_snapshot_{};
  LatestSnapshot<EnergyStats> energy_snapshot_{};
  LatestSnapshot<WaveformSnapshot> waveform_snapshot_{
      LatestSnapshot<WaveformSnapshot>::ZeroInitTag{}};
  LatestSnapshot<CalibrationData> calibration_snapshot_{};
};

}  // namespace power_meter
