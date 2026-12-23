# The phone runtime: an OpenXR runtime that shows a Quest game on a phone's own
# screen, with touch controls for the headset and the controllers. Carried in
# the APK as a game library and added to the games it adapts on a phone.

# What needs no Android, for tests on any host.
add_library(venture_phone_rig STATIC rig.cpp components.cpp)
target_include_directories(venture_phone_rig PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(venture_phone_rig PUBLIC OpenXR::headers)
if(NOT ANDROID)
  return()
endif()

if(CMAKE_HOST_WIN32)
  set(phone_glslc ${VENTURE_ANDROID_NDK}/shader-tools/windows-x86_64/glslc.exe)
else()
  set(phone_glslc ${VENTURE_ANDROID_NDK}/shader-tools/linux-x86_64/glslc)
endif()
set(phone_shaders)
foreach(shader layer.vert layer.frag)
  set(phone_shader ${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.inc)
  add_custom_command(OUTPUT ${phone_shader}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
    COMMAND ${phone_glslc} -O -mfmt=num -o ${phone_shader} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}
    COMMENT "Compiling ${shader}"
    VERBATIM)
  list(APPEND phone_shaders ${phone_shader})
endforeach()

add_library(venture_phone_runtime SHARED runtime.cpp actions.cpp layers.cpp compositor_gles.cpp compositor_vulkan.cpp
  game_gles.cpp jni.cpp ${phone_shaders})
target_include_directories(venture_phone_runtime PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/shaders)
target_link_libraries(venture_phone_runtime PRIVATE venture_phone_rig android log EGL GLESv3 vulkan)
set_target_properties(venture_phone_runtime PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_options(venture_phone_runtime PRIVATE -Wl,--no-undefined
  -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map)
set_property(TARGET venture_phone_runtime APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/exports.map)

# The tests of what a phone needs, as a program for the device itself:
# adb push it to /data/local/tmp and run it there.
set(phone_tests ${PROJECT_SOURCE_DIR}/tests)
add_executable(venture_phone_tests EXCLUDE_FROM_ALL ${phone_tests}/test_main.cpp ${phone_tests}/phone_rig_test.cpp
  ${phone_tests}/native_host_test.cpp ${phone_tests}/import_test.cpp ${phone_tests}/launcher_settings_test.cpp
  ${PROJECT_SOURCE_DIR}/src/launcher/headset_check.cpp)
target_include_directories(venture_phone_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/runtime)
target_link_libraries(venture_phone_tests PRIVATE venture_phone_rig venture_common doctest::doctest miniz log)
