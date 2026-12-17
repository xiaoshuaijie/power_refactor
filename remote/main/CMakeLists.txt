idf_component_register(
  SRCS
    "main.cpp"
    "remote_app.cpp"
  INCLUDE_DIRS
    "."
    "../../main/application/comms"
)

# Keep Eigen / nested libraries in library mode.
set(PROJECT_IS_TOP_LEVEL OFF)

# Reuse the workspace LibXR v2.0.1 ESP-IDF integration.
include("${CMAKE_CURRENT_LIST_DIR}/../../libxr/cmake/esp32.cmake")
