#include "esp_timebase.hpp"
#include "libxr_system.hpp"

extern "C" void app_main(void)
{
    static LibXR::ESP32Timebase timebase;
    LibXR::PlatformInit();
}
