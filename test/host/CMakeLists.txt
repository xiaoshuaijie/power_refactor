cmake_minimum_required(VERSION 3.16)

project(power_sample_host_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(POWER_SAMPLE_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" ON)

if(POWER_SAMPLE_ENABLE_SANITIZERS)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

set(POWER_SAMPLE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(POWER_SAMPLE_APP_DIR "${POWER_SAMPLE_ROOT}/main/application")

# Build LibXR Linux host backend
set(LIBXR_DEBUG_BUILD ON CACHE BOOL "" FORCE)
add_subdirectory("${POWER_SAMPLE_ROOT}/libxr" "${CMAKE_BINARY_DIR}/libxr_build")

# Use the same locked modules as the firmware.
include("${POWER_SAMPLE_ROOT}/Modules/CMakeLists.txt")
include("${POWER_SAMPLE_ROOT}/tools/st7789.cmake")

enable_testing()

# Helper to register a strict host test target (-Wall -Wextra -Werror)
function(power_sample_add_test TARGET_NAME)
  cmake_parse_arguments(ARG "LINK_XR;PURE_CXX17" "" "SOURCES;INCLUDES;DEFINES" ${ARGN})

  add_executable(${TARGET_NAME} ${ARG_SOURCES})
  target_include_directories(
    ${TARGET_NAME}
    PRIVATE
      "${CMAKE_CURRENT_LIST_DIR}"
      "${POWER_SAMPLE_APP_DIR}"
      ${ARG_INCLUDES}
  )

  if(ARG_DEFINES)
    target_compile_definitions(${TARGET_NAME} PRIVATE ${ARG_DEFINES})
  endif()

  if(ARG_LINK_XR)
    target_link_libraries(${TARGET_NAME} PRIVATE xr)
  endif()

  if(ARG_PURE_CXX17)
    set_target_properties(${TARGET_NAME} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
  endif()

  target_compile_options(
    ${TARGET_NAME}
    PRIVATE
      -Wall
      -Wextra
      -Werror
      -UNDEBUG
  )

  add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

set(INA228_TEST_DIR "${POWER_SAMPLE_ROOT}/Modules/xiaoshuaijie/INA228/test")
power_sample_add_test(
  test_ina228_driver
  LINK_XR
  SOURCES "${INA228_TEST_DIR}/ina228_test.cpp"
)

# Pro board Topic integration and fault handling
power_sample_add_test(
  test_ina228
  LINK_XR
  INCLUDES "${INA228_TEST_DIR}"
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_ina228.cpp"
    "${POWER_SAMPLE_APP_DIR}/power_control.cpp"
    "${POWER_SAMPLE_APP_DIR}/sensor_adapter.cpp"
)

power_sample_add_test(
  test_st7789
  LINK_XR
  SOURCES "${POWER_SAMPLE_ROOT}/Modules/xiaoshuaijie/ST7789/test/st7789_test.cpp"
)

power_sample_add_test(
  test_display
  LINK_XR
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_display.cpp"
    "${POWER_SAMPLE_APP_DIR}/ui/ui_manager.cpp"
    "${POWER_SAMPLE_APP_DIR}/ui/strip_canvas.cpp"
)
set_tests_properties(test_display test_ina228 test_ina228_driver PROPERTIES TIMEOUT 15)

# Pure C++17 shared types & lock-free containers
power_sample_add_test(
  test_app_types
  PURE_CXX17
  SOURCES "${CMAKE_CURRENT_LIST_DIR}/test_app_types.cpp"
)

find_package(Threads REQUIRED)
target_link_libraries(test_app_types PRIVATE Threads::Threads)

# P4 ESP-NOW v1 wire protocol, CRC32, and replay protection
power_sample_add_test(
  test_espnow_protocol
  PURE_CXX17
  SOURCES "${CMAKE_CURRENT_LIST_DIR}/test_espnow_protocol.cpp"
)

# P1 SensorAdapter: calibration, double trapezoidal integration, gap reset, waveform
power_sample_add_test(
  test_sensor_adapter
  PURE_CXX17
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_sensor_adapter.cpp"
    "${POWER_SAMPLE_APP_DIR}/sensor_adapter.cpp"
)

# P2 PowerControl: safety state machine, unconditional E-stop, enable_epoch, protections
power_sample_add_test(
  test_power_control
  PURE_CXX17
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_power_control.cpp"
    "${POWER_SAMPLE_APP_DIR}/power_control.cpp"
)

target_link_libraries(test_power_control PRIVATE Threads::Threads)

# P2 SettingsStore & InputBuzzer: CRC32/schema/board fallback, debounce, stuck-key, buzzer
power_sample_add_test(
  test_settings_input
  PURE_CXX17
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_settings_input.cpp"
    "${POWER_SAMPLE_APP_DIR}/settings_store.cpp"
    "${POWER_SAMPLE_APP_DIR}/input_buzzer.cpp"
)

# P3 StripCanvas: clipping, RGB565 byte order, 16-row banding consistency, min/max waveform
power_sample_add_test(
  test_strip_canvas
  PURE_CXX17
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_strip_canvas.cpp"
    "${POWER_SAMPLE_APP_DIR}/ui/strip_canvas.cpp"
)

# P4 UsbConsoleProcessor: CLI + JSON-line parsing, unified enabled semantics, rate limiter
power_sample_add_test(
  test_usb_console
  PURE_CXX17
  DEFINES POWER_METER_NO_LIBXR=1
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_usb_console.cpp"
    "${POWER_SAMPLE_APP_DIR}/comms/usb_console.cpp"
    "${POWER_SAMPLE_APP_DIR}/comms/net_service.cpp"
)

power_sample_add_test(
  test_comms_contract
  PURE_CXX17
  DEFINES POWER_METER_NO_LIBXR=1
  SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/test_comms_contract.cpp"
    "${POWER_SAMPLE_APP_DIR}/comms/usb_console.cpp"
    "${POWER_SAMPLE_APP_DIR}/comms/net_service.cpp"
)
