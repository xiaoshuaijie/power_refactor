idf_component_register(
  SRCS
    "main.cpp"
    "../User/app_main.cpp"
    "application/sensor_adapter.cpp"
    "application/power_control.cpp"
    "application/monitor_archive.cpp"
    "application/input_buzzer.cpp"
    "application/settings_store.cpp"
    "application/power_meter_app.cpp"
    "application/ui/strip_canvas.cpp"
    "application/ui/ui_manager.cpp"
    "application/comms/usb_console.cpp"
    "application/comms/net_service.cpp"
  INCLUDE_DIRS
    "."
    "application"
    "../User"
)

# ESP-IDF's project() wrapper leaves this flag set for nested projects.
# Keep Eigen in library mode so it doesn't build host tests or Fortran BLAS.
set(PROJECT_IS_TOP_LEVEL OFF)

# Cross-check Kconfig board variant against the selected User/xrobot_main.hpp config.
set(_pm_xrobot_header "${CMAKE_CURRENT_LIST_DIR}/../User/xrobot_main.hpp")
if(EXISTS "${_pm_xrobot_header}")
  file(STRINGS "${_pm_xrobot_header}" _pm_xrobot_cfg_lines
       REGEX "^// xrobot: config \"([^\"]+)\"$")
  set(_pm_xrobot_cfg "")
  if(_pm_xrobot_cfg_lines)
    list(GET _pm_xrobot_cfg_lines 0 _pm_cfg_line)
    if(_pm_cfg_line MATCHES "^// xrobot: config \"([^\"]+)\"$")
      set(_pm_xrobot_cfg "${CMAKE_MATCH_1}")
    endif()
  endif()

  if(CONFIG_POWER_METER_BOARD_PRO)
    if(NOT _pm_xrobot_cfg MATCHES "(^|/)xrobot\\.yaml$")
      message(
        FATAL_ERROR
          "[PowerSample] Board variant mismatch: CONFIG_POWER_METER_BOARD_PRO=y requires "
          "User/xrobot_main.hpp generated from User/xrobot.yaml (found '${_pm_xrobot_cfg}'). "
          "Run `xrobot gen -c User/xrobot.yaml` before building."
      )
    endif()
  else()
    if(_pm_xrobot_cfg MATCHES "(^|/)xrobot\\.yaml$")
      message(
        FATAL_ERROR
          "[PowerSample] Board variant mismatch: CONFIG_POWER_METER_BOARD_NORMAL=y cannot build "
          "with User/xrobot.yaml. Run `xrobot gen -c User/Config/normal.yaml` before building."
      )
    endif()
  endif()
endif()

# Enable official XRobot integration (Modules/CMakeLists.txt + freshness check).
set(XROBOT_MODULES_DIR "${CMAKE_CURRENT_LIST_DIR}/../Modules")
include("${CMAKE_CURRENT_LIST_DIR}/../libxr/cmake/esp32.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../tools/st7789.cmake")

# LibXR v2.0.1's SPI completion ISR calls flash-resident GetRxBuffer().
# Override registration only in this driver, without editing the submodule.
set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../libxr/driver/esp/esp_spi.cpp"
             TARGET_DIRECTORY xr APPEND PROPERTY COMPILE_DEFINITIONS
             esp_intr_alloc=PowerSampleSpiIntrAlloc)
