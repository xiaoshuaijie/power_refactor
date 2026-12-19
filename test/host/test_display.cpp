#include <cassert>
#include <chrono>
#include <future>

#include "linux_timebase.hpp"
#include "ui/ui_manager.hpp"

namespace
{
using namespace power_meter;
using LibXR::ErrorCode;

class MockPin : public LibXR::GPIO
{
 public:
  bool level = false;
  int writes = 0;

  bool Read() override { return level; }

  void Write(bool value) override
  {
    level = value;
    ++writes;
  }

  LibXR::ErrorCode EnableInterrupt() override { return LibXR::ErrorCode::NOT_SUPPORT; }

  LibXR::ErrorCode DisableInterrupt() override { return LibXR::ErrorCode::NOT_SUPPORT; }

  LibXR::ErrorCode SetConfig(Configuration) override { return LibXR::ErrorCode::OK; }
};

class DisplayBus : public LibXR::SPI
{
 public:
  alignas(size_t) uint8_t tx[3840]{};
  alignas(size_t) uint8_t rx[3840]{};
  MockPin cs, dc, rst;
  bool fail_rotation = false;
  bool fail_fill = false;
  uint8_t command = 0;
  unsigned transfers = 0;
  unsigned pixels = 0;
  unsigned wake_commands = 0;

  DisplayBus() : SPI({rx, sizeof(rx)}, {tx, sizeof(tx)})
  {
    GetConfig().double_buffer = true;
  }

  ErrorCode ReadAndWrite(LibXR::RawData, LibXR::ConstRawData data, OperationRW&,
                         bool) override
  {
    assert(!cs.level && data.size_ <= 1920);
    if (!dc.level)
    {
      command = *static_cast<const uint8_t*>(data.addr_);
      if (command == 0x11) ++wake_commands;
    }
    else if (command == 0x36 && fail_rotation)
    {
      fail_rotation = false;
      return ErrorCode::TIMEOUT;
    }
    SwitchBuffer();
    return ErrorCode::OK;
  }

  ErrorCode Transfer(size_t n, OperationRW& op, bool in_isr) override
  {
    assert(!in_isr && op.type == OperationRW::OperationType::BLOCK);
    assert(!cs.level && dc.level && command == 0x2C && n <= 1920 && n % 2 == 0);
    if (fail_fill) return ErrorCode::TIMEOUT;
    auto* bytes = static_cast<const uint8_t*>(GetTxBuffer().addr_);
    for (size_t i = 0; i < n; i += 2) assert(bytes[i] == 0xA5 && bytes[i + 1] == 0x17);
    ++transfers;
    pixels += n / 2;
    SwitchBuffer();
    return ErrorCode::OK;
  }
  ErrorCode SetConfig(Configuration) override { return ErrorCode::OK; }
  uint32_t GetMaxBusSpeed() const override { return 40000000; }
  Prescaler GetMaxPrescaler() const override { return Prescaler::DIV_2; }
  ErrorCode MemWrite(uint16_t, LibXR::ConstRawData, OperationRW&, bool) override
  {
    return ErrorCode::NOT_SUPPORT;
  }
  ErrorCode MemRead(uint16_t, LibXR::RawData, OperationRW&, bool) override
  {
    return ErrorCode::NOT_SUPPORT;
  }
};

class Facade : public IAppFacade
{
 public:
  DisplayBus bus;
  SettingsData settings{};
  ui::UIManager* manager = nullptr;
  std::promise<LibXR::Thread> task;
  bool injected = false;
  bool PollUiEvent(UiEvent& ev) override
  {
    if (!injected)
    {
      task.set_value(LibXR::Thread::Current());
      injected = true;
      bus.fail_rotation = true;
      ev.type = UiEventType::ROTATE_TOGGLE;
      return true;
    }
    if (manager->GetStats().frames > 0) manager->Stop();
    return false;
  }
  CommandResult UpdateSettings(const SettingsData& value, CommandSource) override
  {
    settings = value;
    return CommandResult::OK;
  }
  uint32_t NowMs() const override { return LibXR::Timebase::GetMilliseconds(); }
  PowerSnapshot GetPowerSnapshot() const override { return {}; }
  MonitorEvent GetMonitorEvent(MonitorInput, uint32_t) const override { return {}; }
  void GetWaveformSnapshot(WaveformSnapshot&) const override {}
  SettingsData GetSettings() const override { return settings; }
  NetStatus GetNetStatus() const override { return {}; }
  DisplayStats GetDisplayStats() const override { return {}; }
  CommandResult SubmitCommand(const ControlCommand&) override { return {}; }
  CommandResult SubmitCommandAsync(const ControlCommand&) override { return {}; }
  void RequestEmergencyOff(CommandSource, uint32_t) override {}
  CommandResult UpdateCalibration(const CalibrationData&, CommandSource) override
  {
    return {};
  }
  CommandResult ResetEnergy(CommandSource) override { return {}; }
  void PostUiEvent(const UiEvent&) override {}
  void PostAlarmEvent(const AlarmEvent&) override {}
  CommandResult RequestWifiEnable(bool, WifiMode, CommandSource) override { return {}; }
  CommandResult RequestEspNowPairing(bool, CommandSource) override { return {}; }
  void PublishNetStatus(const NetStatus&) override {}
};
}  // namespace

int main()
{
  static LibXR::LinuxTimebase timebase;
  Facade facade;
  auto& bus = facade.bus;
  ST7789 lcd(bus, bus.cs, bus.dc, &bus.rst, nullptr);
  assert(lcd.Init() == ErrorCode::OK);
  assert(lcd.FillScreen(0xA517) == ErrorCode::OK);
  assert(bus.cs.level && bus.pixels == 240 * 135 && bus.transfers == 34);
  bus.fail_fill = true;
  assert(lcd.FillScreen(0xA517) == ErrorCode::TIMEOUT && bus.cs.level);
  bus.fail_fill = false;
  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  assert(lcd.SetSleep(true) == ErrorCode::OK);
  assert(Clock::now() - start >= std::chrono::milliseconds(5));
  start = Clock::now();
  assert(lcd.SetSleep(false) == ErrorCode::OK);
  assert(Clock::now() - start >= std::chrono::milliseconds(120));

  bus.wake_commands = 0;  // Count UI startup and recovery separately from SetSleep.
  facade.settings.rotation = DisplayRotation::DEG_270;
  ui::UIManager ui(lcd, facade,
                   {.play_splash_on_boot = false, .thread_stack_bytes = 1024 * 1024});
  facade.manager = &ui;
  auto handle = facade.task.get_future();
  assert(ui.Start());
  assert(handle.get().Join() == ErrorCode::OK);
  assert(bus.wake_commands == 2);
  assert(ui.GetStats().errors == 1 && ui.GetStats().frames > 0);
  assert(ui.IsDisplayReady() && lcd.IsReady() &&
         lcd.GetRotation() == ST7789::Rotation::DEG_90);
}
