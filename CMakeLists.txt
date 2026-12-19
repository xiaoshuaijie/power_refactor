# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# Match a fresh ESP-IDF build to the configuration selected by XRobot.
# Explicit SDKCONFIG_DEFAULTS and existing sdkconfig choices still take precedence.
if(NOT DEFINED SDKCONFIG_DEFAULTS AND NOT DEFINED ENV{SDKCONFIG_DEFAULTS}
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/User/xrobot_main.hpp")
  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/User/xrobot_main.hpp" _pro_config
       REGEX "^// xrobot: config \"xrobot[.]yaml\"$")
  if(_pro_config)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;User/Config/pro.defaults")
  endif()
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(power_sample)
