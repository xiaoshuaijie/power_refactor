# Keep the XRobot checkout pristine. Use the same patched display header on
# ESP-IDF and Linux until the ST7789 changes are available from a pinned ref.
set(_st_source "${CMAKE_CURRENT_LIST_DIR}/../Modules/xiaoshuaijie/ST7789/ST7789.hpp")
set(_st_patch "${CMAKE_CURRENT_LIST_DIR}/st7789-display.patch")
set(_st_dir "${CMAKE_CURRENT_BINARY_DIR}/st7789")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_st_patch}")
file(MAKE_DIRECTORY "${_st_dir}")
configure_file("${_st_source}" "${_st_dir}/ST7789.hpp" COPYONLY)

# Existing developer checkouts may already contain these changes.
# An explicit git dir stops git apply from discovering the parent checkout
# and silently skipping paths outside its current repository prefix.
find_package(Git REQUIRED)
set(_st_apply "${GIT_EXECUTABLE}" -c core.autocrlf=false --git-dir=.git apply --no-index)
execute_process(
  COMMAND ${_st_apply} --reverse --check "${_st_patch}"
  WORKING_DIRECTORY "${_st_dir}" RESULT_VARIABLE _st_unpatched ERROR_QUIET
)
if(_st_unpatched)
  execute_process(
    COMMAND ${_st_apply} "${_st_patch}"
    WORKING_DIRECTORY "${_st_dir}" RESULT_VARIABLE _st_result ERROR_VARIABLE _st_error
  )
  if(_st_result)
    message(FATAL_ERROR "ST7789 patch failed: ${_st_error}")
  endif()
endif()
target_include_directories(xr BEFORE PUBLIC "${_st_dir}")
