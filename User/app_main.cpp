#include "app_main.hpp"

#include <cstddef>
#include <cstdint>

#include "ST7789.hpp"
#include "driver/gpio.h"
#include "driver/i2c_types.h"
#include "driver/ledc.h"
#include "driver/spi_common.h"
#include "esp32_nvs_flash_database.hpp"
#include "esp_cdc_jtag.hpp"
#include "esp_gpio.hpp"
#include "esp_i2c.hpp"
#include "esp_intr_alloc.h"
#include "esp_pwm.hpp"
#include "esp_spi.hpp"
#include "esp_timebase.hpp"
#include "esp_watchdog.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "libxr.hpp"
#include "libxr_system.hpp"
#include "power_meter_app.hpp"
#include "ramfs.hpp"
#include "sdkconfig.h"
#include "thread.hpp"
#include "xrobot_main.hpp"

#if defined(CONFIG_POWER_METER_BOARD_PRO) && CONFIG_POWER_METER_BOARD_PRO
#include "ina228_probe.hpp"
#endif

// Defer LCD DMA completion while the flash cache is disabled for NVS writes.
// Only esp_spi.cpp is compiled with the allocator redirect (main/CMakeLists.txt).
extern "C" esp_err_t PowerSampleSpiIntrAlloc(int source, int flags,
                                             intr_handler_t handler, void* arg,
                                             intr_handle_t* handle)
{
  return esp_intr_alloc(source, flags & ~ESP_INTR_FLAG_IRAM, handler, arg, handle);
}

namespace
{

// Four RGB565 scanlines per DMA block. Each 16-line strip uses four transfers.
constexpr size_t LCD_DMA_BYTES = 240U * 2U * 4U;
alignas(size_t) uint8_t lcd_spi_rx_buf[2U * LCD_DMA_BYTES] = {};
alignas(size_t) uint8_t lcd_spi_tx_buf[2U * LCD_DMA_BYTES] = {};

}  // namespace

[[noreturn]] void PowerSampleAppMain()
{
  // Safety-first: force load output OFF immediately on boot before any peripheral init.
  static LibXR::ESP32GPIO power_en(GPIO_NUM_10);
  power_en.Write(false);
  power_en.SetConfig({LibXR::GPIO::Direction::OUTPUT_PUSH_PULL, LibXR::GPIO::Pull::DOWN});
  power_en.Write(false);
  // Push-pull setup disables input. Re-enable only the pad's input buffer for
  // diagnostics.
  const bool power_en_readable = gpio_input_enable(GPIO_NUM_10) == ESP_OK;

  // Timebase and LibXR platform runtime.
  static LibXR::ESP32Timebase timebase;
  LibXR::PlatformInit();

  // Buttons (active-low with internal pull-up; GPIO9 is also ESP32-C3 boot strap pin).
  static LibXR::ESP32GPIO btn_left(GPIO_NUM_9);
  static LibXR::ESP32GPIO btn_mid(GPIO_NUM_21);
  static LibXR::ESP32GPIO btn_right(GPIO_NUM_20);
  btn_left.SetConfig({LibXR::GPIO::Direction::INPUT, LibXR::GPIO::Pull::UP});
  btn_mid.SetConfig({LibXR::GPIO::Direction::INPUT, LibXR::GPIO::Pull::UP});
  btn_right.SetConfig({LibXR::GPIO::Direction::INPUT, LibXR::GPIO::Pull::UP});

  // Display control pins (CS, DC, RST; backlight is hardware-tied on PCB).
  static LibXR::ESP32GPIO lcd_cs(GPIO_NUM_7);
  static LibXR::ESP32GPIO lcd_dc(GPIO_NUM_1);
  static LibXR::ESP32GPIO lcd_rst(GPIO_NUM_0);
  lcd_cs.SetConfig({LibXR::GPIO::Direction::OUTPUT_PUSH_PULL, LibXR::GPIO::Pull::NONE});
  lcd_dc.SetConfig({LibXR::GPIO::Direction::OUTPUT_PUSH_PULL, LibXR::GPIO::Pull::NONE});
  lcd_rst.SetConfig({LibXR::GPIO::Direction::OUTPUT_PUSH_PULL, LibXR::GPIO::Pull::NONE});
  lcd_cs.Write(true);
  lcd_dc.Write(true);
  lcd_rst.Write(true);
  // Keep reset driven high while allowing the diagnostic sampler to read the pad.
  gpio_input_enable(GPIO_NUM_0);

  // Passive buzzer PWM (GPIO6, disabled on startup).
  static LibXR::ESP32PWM buzzer_pwm(GPIO_NUM_6, LEDC_CHANNEL_0, LEDC_TIMER_0);
  buzzer_pwm.Disable();

  // Power sensor I2C bus (SCL=GPIO4, SDA=GPIO5, 400 kHz, 50 ms timeout).
  static LibXR::ESP32I2C meter_i2c(I2C_NUM_0, GPIO_NUM_4, GPIO_NUM_5, 400000U, true, 50U);

  // ST7789 SPI2 bus (SCLK=GPIO2, MISO=unconnected, MOSI=GPIO3, mode 0, 40 MHz DMA).
  // Keep one-byte ST7789 opcodes on DMA too. Switching back to polling after a
  // DMA range write on ESP32-C3 can leave the panel showing its previous frame.
  static LibXR::ESP32SPI lcd_spi(
      SPI2_HOST, GPIO_NUM_2, -1, GPIO_NUM_3,
      LibXR::RawData(lcd_spi_rx_buf, sizeof(lcd_spi_rx_buf)),
      LibXR::RawData(lcd_spi_tx_buf, sizeof(lcd_spi_tx_buf)),
      {LibXR::SPI::ClockPolarity::LOW, LibXR::SPI::ClockPhase::EDGE_1,
       LibXR::SPI::Prescaler::DIV_2, true},
      0U, true);

  // USB Serial/JTAG CDC backend (exclusive owner; IDF consoles disabled in sdkconfig).
  static LibXR::ESP32CDCJtag usb_cdc(1024, 6144, 8);
  LibXR::STDIO::read_ = usb_cdc.read_port_;
  LibXR::STDIO::write_ = usb_cdc.write_port_;

  // Persistent NVS database, RamFS, and hardware watchdog.
  static LibXR::ESP32NvsFlashDatabase database("meter_cfg");
  static LibXR::RamFS ramfs("PowerMeter");
  static LibXR::ESP32Watchdog watchdog(2000, 500);

  // Unconditional XRobot hardware registrations (never place inside #if/#ifdef).
  XR_REGISTER(power_en, LibXR::GPIO);
  XR_REGISTER(btn_left, LibXR::GPIO);
  XR_REGISTER(btn_mid, LibXR::GPIO);
  XR_REGISTER(btn_right, LibXR::GPIO);
  XR_REGISTER(lcd_cs, LibXR::GPIO);
  XR_REGISTER(lcd_dc, LibXR::GPIO);
  XR_REGISTER(lcd_rst, LibXR::GPIO);
  XR_REGISTER(buzzer_pwm, LibXR::PWM);
  XR_REGISTER(meter_i2c, LibXR::I2C);
  XR_REGISTER(lcd_spi, LibXR::SPI);
  XR_REGISTER(usb_cdc, LibXR::UART);
  XR_REGISTER(database, LibXR::Database);
  XR_REGISTER(ramfs, LibXR::RamFS);
  XR_REGISTER(watchdog, LibXR::Watchdog);

  // ST7789 driver instance (initialized exclusively inside UIManager LOW-priority task).
  static ST7789 display(lcd_spi, lcd_cs, lcd_dc, &lcd_rst, nullptr);

  // Assemble and start full P1+P2+P3+P4 application (static storage, zero stack bloat).
  static power_meter::PowerMeterApp app({
#if defined(CONFIG_POWER_METER_BOARD_PRO) && CONFIG_POWER_METER_BOARD_PRO
      .board_variant = power_meter::BoardVariant::PRO_INA228,
#else
      .board_variant = power_meter::BoardVariant::NORMAL_INA226,
#endif
      .power_en = &power_en,
      .power_en_readable = power_en_readable,
      .btn_left = &btn_left,
      .btn_mid = &btn_mid,
      .btn_right = &btn_right,
      .lcd_reset_sense = &lcd_rst,
      .buzzer_pwm = &buzzer_pwm,
      .display = &display,
      .usb_uart = &usb_cdc,
      .database = &database,
      .watchdog = &watchdog,
  });
  app.Start();

#if defined(CONFIG_POWER_METER_BOARD_PRO) && CONFIG_POWER_METER_BOARD_PRO
  // Keep the control task running during startup retries. Both boards use address 0x40.
  while (!power_meter::ProbeIna228(meter_i2c, ProjectConstexpr::INA228_ADDRESS))
  {
    LibXR::Thread::Sleep(1000);
  }
#endif

  // Both variants run the selected sensor's OnMonitor() in the generated loop.
  vTaskPrioritySet(nullptr, static_cast<UBaseType_t>(LibXR::Thread::Priority::HIGH));
  XROBOT_MAIN();
}
