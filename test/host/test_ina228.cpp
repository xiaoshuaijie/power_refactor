#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "INA228.hpp"
#include "ina228_probe.hpp"
#include "linux_timebase.hpp"
#include "sensor_adapter.hpp"
#include "thread.hpp"

namespace
{

class MockINA228Bus : public LibXR::I2C
{
 public:
  uint8_t regs[64][5] = {};
  uint16_t last_written[64] = {};
  int fail_read_reg = -1;
  unsigned writes = 0;

  void SetReg16(uint8_t reg, uint16_t value)
  {
    regs[reg][0] = static_cast<uint8_t>(value >> 8);
    regs[reg][1] = static_cast<uint8_t>(value & 0xFFu);
  }

  void SetSigned20(uint8_t reg, int32_t value)
  {
    const uint32_t RAW = (static_cast<uint32_t>(value) & 0xFFFFFu) << 4;
    regs[reg][0] = static_cast<uint8_t>((RAW >> 16) & 0xFFu);
    regs[reg][1] = static_cast<uint8_t>((RAW >> 8) & 0xFFu);
    regs[reg][2] = static_cast<uint8_t>(RAW & 0xFFu);
  }

  void SetReg40(uint8_t reg, uint64_t value)
  {
    regs[reg][0] = static_cast<uint8_t>((value >> 32) & 0xFFu);
    regs[reg][1] = static_cast<uint8_t>((value >> 24) & 0xFFu);
    regs[reg][2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
    regs[reg][3] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    regs[reg][4] = static_cast<uint8_t>(value & 0xFFu);
  }

  LibXR::ErrorCode Read(uint16_t, LibXR::RawData, LibXR::ReadOperation&, bool) override
  {
    return LibXR::ErrorCode::NOT_SUPPORT;
  }

  LibXR::ErrorCode Write(uint16_t, LibXR::ConstRawData, LibXR::WriteOperation&,
                         bool) override
  {
    return LibXR::ErrorCode::NOT_SUPPORT;
  }

  LibXR::ErrorCode SetConfig(Configuration) override { return LibXR::ErrorCode::OK; }

  LibXR::ErrorCode MemRead(uint16_t slave_addr, uint16_t mem_addr,
                           LibXR::RawData read_data, LibXR::ReadOperation&,
                           MemAddrLength mem_addr_size, bool in_isr) override
  {
    assert(slave_addr == 0x40);
    assert(mem_addr < 64);
    assert(read_data.size_ <= 5);
    assert(mem_addr_size == MemAddrLength::BYTE_8);
    assert(!in_isr);
    if (static_cast<int>(mem_addr) == fail_read_reg)
    {
      return LibXR::ErrorCode::TIMEOUT;
    }
    std::memcpy(read_data.addr_, regs[mem_addr], read_data.size_);
    return LibXR::ErrorCode::OK;
  }

  LibXR::ErrorCode MemWrite(uint16_t slave_addr, uint16_t mem_addr,
                            LibXR::ConstRawData write_data, LibXR::WriteOperation&,
                            MemAddrLength mem_addr_size, bool in_isr) override
  {
    assert(slave_addr == 0x40);
    assert(mem_addr < 64);
    assert(write_data.size_ == 2);
    assert(mem_addr_size == MemAddrLength::BYTE_8);
    assert(!in_isr);
    const auto* bytes = static_cast<const uint8_t*>(write_data.addr_);
    const uint16_t VAL =
        static_cast<uint16_t>((static_cast<uint16_t>(bytes[0]) << 8) | bytes[1]);
    ++writes;
    last_written[mem_addr] = VAL;
    SetReg16(static_cast<uint8_t>(mem_addr), VAL);
    return LibXR::ErrorCode::OK;
  }
};

bool Approx(float a, float b, float eps = 1.0e-3f) { return std::fabs(a - b) <= eps; }

}  // namespace

int main()
{
  static LibXR::LinuxTimebase timebase;
  MockINA228Bus bus;
  assert(!power_meter::ProbeIna228(bus, 0x50));
  assert(!power_meter::ProbeIna228(bus, 0x40));
  bus.SetReg16(0x3E, 0x5449);
  bus.SetReg16(0x3F, 0x2260);
  assert(!power_meter::ProbeIna228(bus, 0x40));
  bus.SetReg16(0x3F, 0x2281);
  bus.fail_read_reg = 0x3F;
  assert(!power_meter::ProbeIna228(bus, 0x40));
  bus.fail_read_reg = -1;
  assert(power_meter::ProbeIna228(bus, 0x40));
  assert(bus.writes == 0);

  // The bare constructor and the legacy six-field aggregate must agree.
  MockINA228Bus default_bus;
  INA228 defaults(default_bus);
  assert(default_bus.last_written[0x01] == 0xFB68);

  // Subscribe before XRobot constructs the publisher, as in PowerMeterApp::Start.
  struct Receiver
  {
    unsigned count = 0;
    power_meter::SensorAdapter adapter;
  } receiver;
  auto topic = LibXR::Topic::CreateTopic<INA228::Data>("ina228_data");
  auto cb = LibXR::Topic::Callback::Create(
      [](bool, Receiver* rx, const INA228::Data& d)
      {
        ++rx->count;
        rx->adapter.RecordPoll(d.timestamp_ms);
        rx->adapter.IngestIna228(d.bus_voltage_v, d.shunt_voltage_v, d.current_a,
                                 d.die_temperature_c, d.timestamp_ms, d.valid,
                                 d.has_die_temp);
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

  // Upstream reports each unsuccessful attempt as invalid, including conversion wait.
  bus.SetReg16(0x0B, 0x0001);
  assert(!poll().valid);
  bus.SetReg16(0x0B, 0x0000);
  assert(!poll().valid);
  bus.SetReg16(0x0B, 0x0203);
  assert(!poll().valid);
  bus.SetReg16(0x0B, 0x0003);
  bus.fail_read_reg = 0x07;
  assert(!poll().valid);
  bus.fail_read_reg = -1;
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
  std::puts("Pro INA228 integration passed");
  return 0;
}
