#pragma once

#include "INA228.hpp"
#include "sensor_adapter.hpp"

namespace power_meter
{

/// @brief 仅等待转换时跳过本轮，不刷新有效时间，也不中断积分。
///        Skip only pending conversions without refreshing age or breaking integration.
inline bool ProcessIna228(SensorAdapter& adapter, const INA228::Data& data,
                          MeterSample& sample)
{
  adapter.RecordPoll(data.timestamp_ms);
  if (data.status == INA228::Status::NOT_READY)
  {
    return false;
  }
  sample = adapter.IngestIna228(data.bus_voltage_v, data.shunt_voltage_v, data.current_a,
                                data.die_temperature_c, data.timestamp_ms, data.valid,
                                data.has_die_temp);
  switch (data.status)
  {
    case INA228::Status::MATH_OVERFLOW:
    case INA228::Status::ENERGY_OVERFLOW:
    case INA228::Status::CHARGE_OVERFLOW:
      sample.sensor_fault = FaultCode::SENSOR_OVERFLOW;
      break;
    case INA228::Status::MEMORY_ERROR:
      sample.sensor_fault = FaultCode::SENSOR_MEMORY;
      break;
    case INA228::Status::DEVICE_MISMATCH:
      sample.sensor_fault = FaultCode::SENSOR_ID;
      break;
    case INA228::Status::CONVERSION_TIMEOUT:
      sample.sensor_fault = FaultCode::SENSOR_STALE;
      break;
    case INA228::Status::I2C_ERROR:
      sample.sensor_fault = FaultCode::SENSOR_OFFLINE;
      break;
    default:
      break;
  }
  return true;
}

}  // namespace power_meter
