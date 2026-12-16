idf_component_register(SRCS "main.cpp")

set(LIBXR_SYSTEM freertos)
set(LIBXR_DRIVER esp)
# ESP-IDF's project() wrapper leaves this flag set for nested projects.
# Keep Eigen in library mode so it doesn't build host tests or Fortran BLAS.
set(PROJECT_IS_TOP_LEVEL OFF)
add_subdirectory("../libxr" "${CMAKE_CURRENT_BINARY_DIR}/libxr")

# LibXR includes FreeRTOS headers without the freertos/ prefix.
idf_component_get_property(freertos_include freertos ORIG_INCLUDE_PATH)
target_include_directories(xr PUBLIC "${freertos_include}")
target_link_libraries(xr PUBLIC
    idf::freertos idf::esp_timer idf::esp_adc idf::esp_driver_gpio
    idf::esp_driver_ledc idf::esp_driver_spi idf::esp_wifi idf::nvs_flash)
target_link_libraries(${COMPONENT_LIB} PRIVATE xr)
