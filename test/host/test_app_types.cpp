#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>

#include "app_types.hpp"
#include "test_harness.hpp"

namespace
{

using namespace power_meter;

void TestCalibrationAndProtectionValidation()
{
  CalibrationData cal{};
  EXPECT_TRUE(CalibrationData::IsValid(cal));

  cal.shunt_gain = 0.0f;
  EXPECT_FALSE(CalibrationData::IsValid(cal));
  cal.shunt_gain = -1.0f;
  EXPECT_FALSE(CalibrationData::IsValid(cal));
  cal.shunt_gain = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(CalibrationData::IsValid(cal));
  cal.shunt_gain = std::numeric_limits<float>::infinity();
  EXPECT_FALSE(CalibrationData::IsValid(cal));

  cal = CalibrationData{};
  cal.voltage_gain = 0.0f;
  EXPECT_FALSE(CalibrationData::IsValid(cal));
  cal.voltage_gain = 10.5f;
  EXPECT_FALSE(CalibrationData::IsValid(cal));

  cal = CalibrationData{};
  cal.current_offset_a = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(CalibrationData::IsValid(cal));

  ProtectionConfig p{};
  EXPECT_TRUE(ProtectionConfig::IsValid(p));
  p.ocp_limit_a = 0.0f;
  EXPECT_FALSE(ProtectionConfig::IsValid(p));
  p = ProtectionConfig{};
  p.uvp_limit_v = p.ovp_limit_v;
  EXPECT_FALSE(ProtectionConfig::IsValid(p));
  p = ProtectionConfig{};
  p.sensor_stale_timeout_ms = 10u;
  EXPECT_FALSE(ProtectionConfig::IsValid(p));
  p = ProtectionConfig{};
  p.remote_lease_timeout_ms = 100u;
  EXPECT_FALSE(ProtectionConfig::IsValid(p));
}

void TestSettingsDefaultsAndValidation()
{
  const SettingsData norm = MakeDefaultSettings(BoardVariant::NORMAL_INA226);
  EXPECT_TRUE(SettingsData::IsValid(norm, BoardVariant::NORMAL_INA226));
  EXPECT_FALSE(SettingsData::IsValid(norm, BoardVariant::PRO_INA228));
  EXPECT_FALSE(SettingsData::IsValid(norm, BoardVariant::UNKNOWN));
  EXPECT_FALSE(norm.wifi_enabled);
  EXPECT_FALSE(norm.allow_remote_fault_clear);
  EXPECT_NEAR(norm.protection.ocp_limit_a, 20.0, 1e-6);
  EXPECT_NEAR(norm.protection.ovp_limit_v, 30.0, 1e-6);

  const SettingsData pro = MakeDefaultSettings(BoardVariant::PRO_INA228);
  EXPECT_TRUE(SettingsData::IsValid(pro, BoardVariant::PRO_INA228));
  EXPECT_FALSE(SettingsData::IsValid(pro, BoardVariant::NORMAL_INA226));
  EXPECT_NEAR(pro.protection.ocp_limit_a, 40.0, 1e-6);
  EXPECT_NEAR(pro.protection.ovp_limit_v, 60.0, 1e-6);

  // Unterminated string rejected
  SettingsData bad = norm;
  std::memset(bad.wifi_ap_ssid, 'A', sizeof(bad.wifi_ap_ssid));
  EXPECT_FALSE(SettingsData::IsValid(bad, BoardVariant::NORMAL_INA226));

  // Invalid channel rejected
  bad = norm;
  bad.espnow_channel = 0u;
  EXPECT_FALSE(SettingsData::IsValid(bad, BoardVariant::NORMAL_INA226));
  bad.espnow_channel = 15u;
  EXPECT_FALSE(SettingsData::IsValid(bad, BoardVariant::NORMAL_INA226));
}

void TestLatestSnapshotAndQueues()
{
  LatestSnapshot<PowerSnapshot> snap;
  PowerSnapshot out{};
  uint32_t ver = 0u;
  EXPECT_TRUE(snap.LoadLatest(out, ver));
  EXPECT_EQ(out.state, PowerState::BOOT_SELF_TEST);
  EXPECT_FALSE(snap.LoadLatest(out, ver));

  PowerSnapshot next{};
  next.snapshot_seq = 7u;
  next.state = PowerState::ON;
  next.output_enabled = true;
  next.sample.bus_voltage_v = 24.5f;
  snap.Store(next);

  EXPECT_TRUE(snap.LoadLatest(out, ver));
  EXPECT_EQ(out.snapshot_seq, 7u);
  EXPECT_EQ(out.state, PowerState::ON);
  EXPECT_TRUE(out.output_enabled);
  EXPECT_NEAR(out.sample.bus_voltage_v, 24.5, 1e-5);
  EXPECT_FALSE(snap.LoadLatest(out, ver));

  SpscRing<uint32_t, 4u> ring;
  EXPECT_TRUE(ring.Empty());
  for (uint32_t i = 1u; i <= 4u; ++i)
  {
    EXPECT_TRUE(ring.Push(i * 10u));
  }
  EXPECT_FALSE(ring.Push(50u));
  EXPECT_EQ(ring.Size(), 4u);
  for (uint32_t i = 1u; i <= 4u; ++i)
  {
    uint32_t v = 0u;
    EXPECT_TRUE(ring.Pop(v));
    EXPECT_EQ(v, i * 10u);
  }
  EXPECT_TRUE(ring.Empty());

  AtomicSlotQueue<uint32_t, 4u> q;
  for (uint32_t i = 1u; i <= 4u; ++i)
  {
    EXPECT_TRUE(q.Put(i + 100u));
  }
  EXPECT_FALSE(q.Put(999u));
  for (uint32_t i = 1u; i <= 4u; ++i)
  {
    uint32_t v = 0u;
    EXPECT_TRUE(q.Get(v));
    EXPECT_EQ(v, i + 100u);
  }
  uint32_t empty_val = 0u;
  EXPECT_FALSE(q.Get(empty_val));
}

void TestSnapshotReaders()
{
  using Payload = std::array<uint32_t, 64>;
  LatestSnapshot<Payload> snapshot;
  std::atomic<bool> done{false};
  std::atomic<bool> torn{false};
  std::atomic<unsigned> ready{0};
  auto reader = [&]()
  {
    ready.fetch_add(1);
    do
    {
      auto value = snapshot.Get();
      for (auto word : value)
        if (word != value.front()) torn.store(true);
    } while (!done.load());
  };
  std::thread a(reader);
  std::thread b(reader);
  while (ready.load() != 2) std::this_thread::yield();
  Payload value{};
  for (uint32_t i = 1; i <= 20000; ++i)
  {
    value.fill(i);
    snapshot.Store(value);
  }
  done.store(true);
  a.join();
  b.join();
  EXPECT_FALSE(torn.load());
  EXPECT_EQ(snapshot.Get(), value);
}

}  // namespace

int main()
{
  RUN_TEST(TestCalibrationAndProtectionValidation);
  RUN_TEST(TestSettingsDefaultsAndValidation);
  RUN_TEST(TestLatestSnapshotAndQueues);
  RUN_TEST(TestSnapshotReaders);
  return test_harness::Finish("app_types");
}
