#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

#include "INA228.hpp"
#include "ina228_mock.hpp"
#include "ina228_sample.hpp"
#include "linux_timebase.hpp"
#include "power_control.hpp"
#include "sensor_adapter.hpp"
#include "thread.hpp"

namespace
{

bool Approx(float a, float b, float eps = 1.0e-3f) { return std::fabs(a - b) <= eps; }

}  // namespace

int main()
{
  static LibXR::LinuxTimebase timebase;
  MockINA228Bus bus;
  using Status = INA228::Status;
  // Subscribe before XRobot constructs the publisher, as in PowerMeterApp::Start.
  struct Receiver
  {
    unsigned count = 0;
    power_meter::SensorAdapter adapter;
    power_meter::MeterSample latest{};
    bool forwarded = false;
  } receiver;
  auto topic = LibXR::Topic::CreateTopic<INA228::Data>("ina228_data");
  auto cb = LibXR::Topic::Callback::Create(
      [](bool, Receiver* rx, const INA228::Data& d)
      {
        ++rx->count;
        rx->forwarded = power_meter::ProcessIna228(rx->adapter, d, rx->latest);
      },
      &receiver);
  topic.RegisterCallback(cb);
  INA228 sensor(bus, {.i2c_addr = 64,
                      .shunt_resistor_uohm = 500,
                      .adcrange_div4 = false,
                      .sample_interval_ms = 10,
                      .data_topic_name = "ina228_data",
                      .auto_init = true});
  assert(bus.writes == 3);
  assert(bus.last_written[0x00] == 0x0000);
  assert(bus.last_written[0x01] == 0xFB68);
  assert(bus.last_written[0x02] == 0x1000);

  auto poll = [&]()
  {
    const unsigned before = receiver.count;
    LibXR::Thread::Sleep(15);
    sensor.OnMonitor();
    assert(receiver.count == before + 1);
    return receiver.adapter.GetLatestSample();
  };

  bus.SetReg16(0x0B, 0x0003);
  bus.SetSigned20(0x04, 16000);
  bus.SetSigned20(0x05, 122880);
  bus.SetSigned20(0x07, 16000);
  bus.SetReg16(0x06, 32 * 128);
  bus.SetReg40(0x09, 100);
  bus.SetReg40(0x0A, 1600);
  auto sample = poll();
  assert(sample.valid && sample.has_die_temp);
  assert(Approx(sample.shunt_voltage_v, 0.005f, 1.0e-5f));
  assert(Approx(sample.bus_voltage_v, 24.0f));
  assert(Approx(sample.current_a, 10.0f));
  assert(Approx(sample.power_w, 240.0f));
  assert(Approx(sample.die_temp_c, 32.0f));
  assert(Approx(sensor.GetData().energy_j, 3.2f));
  assert(Approx(sensor.GetData().charge_c, 1.0f));

  bus.SetSigned20(0x07, -16000);
  sample = poll();
  assert(sample.valid && Approx(sample.current_a, -10.0f));
  assert(Approx(sample.power_w, -240.0f));

  // Waiting does not replace the previous sample or feed the freshness watchdog.
  bus.SetReg16(0x0B, 0x0001);
  assert(poll().valid && !receiver.forwarded &&
         sensor.GetData().status == Status::NOT_READY);
  for (auto [diag, status] : {std::pair{0x0203, Status::MATH_OVERFLOW},
                              std::pair{0x0803, Status::ENERGY_OVERFLOW},
                              std::pair{0x0403, Status::CHARGE_OVERFLOW}})
  {
    bus.SetReg16(0x0B, diag);
    assert(!poll().valid && receiver.forwarded);
    assert(sensor.GetData().status == status);
    assert(receiver.latest.sensor_fault == power_meter::FaultCode::SENSOR_OVERFLOW);
  }
  bus.SetReg16(0x0B, 0x0000);
  assert(!poll().valid && sensor.GetData().status == Status::MEMORY_ERROR);
  assert(sensor.ConfigureDevice());
  bus.SetReg16(0x0B, 0x0003);
  bus.fail_read_reg = 0x07;
  assert(!poll().valid && sensor.GetData().status == Status::I2C_ERROR);
  bus.fail_read_reg = -1;
  assert(sensor.ConfigureDevice());
  assert(poll().valid);
  assert(receiver.adapter.GetEnergyStats().valid_samples == 3);
  assert(sensor.ResetAccumulators());
  assert(bus.last_written[0x00] == 0);

  // Four averages and 540 µs on every channel. A failed temperature read still
  // invalidates the sample while that channel is enabled.
  INA228::Param param{.i2c_addr = 64,
                      .shunt_resistor_uohm = 500,
                      .adcrange_div4 = false,
                      .sample_interval_ms = 10,
                      .data_topic_name = "ina228_data",
                      .auto_init = true,
                      .averaging = INA228::Averaging::AVG_4,
                      .bus_conv_time = INA228::ConversionTime::US_540,
                      .shunt_conv_time = INA228::ConversionTime::US_540,
                      .temp_conv_time = INA228::ConversionTime::US_540};
  INA228 averaged(bus, param);
  assert(bus.last_written[0x01] == 0xF921);
  bus.fail_read_reg = 0x06;
  LibXR::Thread::Sleep(15);
  averaged.OnMonitor();
  assert(!averaged.GetData().valid);

  // Distinct times catch swapped bit fields. Manual configuration must reuse
  // the selected settings and never read DIETEMP in bus + shunt mode.
  param.auto_init = false;
  param.shunt_conv_time = INA228::ConversionTime::US_2074;
  param.temp_conv_time = INA228::ConversionTime::US_150;
  param.sample_die_temp = false;
  const unsigned writes_before = bus.writes;
  INA228 without_temp(bus, param);
  assert(bus.writes == writes_before);
  assert(without_temp.ConfigureDevice());
  assert(bus.last_written[0x01] == 0xB991);
  const unsigned count_before = receiver.count;
  LibXR::Thread::Sleep(15);
  without_temp.OnMonitor();
  assert(receiver.count == count_before + 1);
  assert(without_temp.GetData().valid && !without_temp.GetData().has_die_temp);
  sample = receiver.adapter.GetLatestSample();
  assert(sample.valid && !sample.has_die_temp);
  assert(Approx(sample.current_a, -10.0f));
  assert(Approx(sample.bus_voltage_v, 24.0f));
  // Pro single-shot: an early poll never retriggers a conversion or reads stale data.
  MockINA228Bus single;
  single.expected_timeout_ms = 17;
  single.fail_write_reg = 0x00;
  param.auto_init = true;
  param.triggered = true;
  param.sample_die_temp = true;
  param.i2c_timeout_ms = 17;
  param.retry_interval_ms = 30;
  param.conversion_timeout_ms = 100;
  INA228 pro(single, param);
  assert(!pro.IsConfigured() && single.writes == 1);
  pro.OnMonitor();
  assert(single.writes == 1);
  single.fail_write_reg = -1;
  LibXR::Thread::Sleep(35);
  pro.OnMonitor();
  assert(pro.IsConfigured() && single.last_written[1] == 0x7991);
  const auto after_start = single.writes;
  single.SetReg16(11, 1);
  LibXR::Thread::Sleep(12);
  pro.OnMonitor();
  assert(pro.GetData().status == Status::NOT_READY && !receiver.forwarded);
  assert(single.reads[4] == 0 && single.writes == after_start);
  single.SetReg16(11, 3);
  single.SetSigned20(5, 122880);
  single.SetSigned20(7, 3200);
  pro.OnMonitor();
  assert(receiver.forwarded && receiver.latest.valid);
  assert(!pro.GetData().accumulators_valid && single.reads[9] == 0 &&
         single.reads[10] == 0);
  assert(Approx(receiver.latest.power_w, 48.0f));
  const auto count = receiver.count;
  pro.OnMonitor();
  assert(single.writes == after_start + 1 && receiver.count == count);
  single.SetReg16(11, 1);
  LibXR::Thread::Sleep(105);
  pro.OnMonitor();
  assert(pro.GetData().status == Status::CONVERSION_TIMEOUT && !pro.IsConfigured());

  using namespace power_meter;
  for (auto [status, code] :
       {std::pair{Status::MATH_OVERFLOW, FaultCode::SENSOR_OVERFLOW},
        std::pair{Status::MEMORY_ERROR, FaultCode::SENSOR_MEMORY},
        std::pair{Status::I2C_ERROR, FaultCode::SENSOR_OFFLINE},
        std::pair{Status::DEVICE_MISMATCH, FaultCode::SENSOR_ID},
        std::pair{Status::CONVERSION_TIMEOUT, FaultCode::SENSOR_STALE}})
  {
    PowerControl control({}, {});
    INA228::Data d{};
    d.timestamp_ms = 100;
    d.bus_voltage_v = 24;
    d.current_a = 2;
    d.valid = true;
    d.status = Status::OK;
    SensorAdapter adapter;
    MeterSample m{};
    assert(ProcessIna228(adapter, d, m) && control.PushSample(m, {}));
    control.Step(100);
    ControlCommand cmd{};
    cmd.type = CommandType::SET_OUTPUT;
    cmd.source = CommandSource::LOCAL_BUTTON;
    cmd.enabled = true;
    assert(control.ProcessCommandImmediate(cmd, 100) == CommandResult::OK);
    d.timestamp_ms = 102;
    d.valid = false;
    d.status = Status::NOT_READY;
    assert(!ProcessIna228(adapter, d, m));
    control.Step(102);
    assert(control.IsOutputEnabled());
    d.timestamp_ms = 110;
    d.valid = true;
    d.status = Status::OK;
    assert(ProcessIna228(adapter, d, m) &&
           adapter.GetEnergyStats().active_runtime_ms == 10);
    d.timestamp_ms = 111;
    d.valid = false;
    d.status = status;
    assert(ProcessIna228(adapter, d, m) && control.PushSample(m, {}));
    control.Step(111);
    assert(!control.IsOutputEnabled() && control.GetFaultRecord().code == code);
  }
  std::puts("Pro INA228 integration passed");
  return 0;
}
