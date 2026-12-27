# The ARM32 translator for Android: runs a game that ships only armeabi-v7a
# code on a CPU without AArch32, inside the game's own process. ART runs the
# game's Java; this library runs its 32-bit libraries on the guest runtime's
# core, linker, libc and JIT (src/runtime, src/jit).
#
# The tests are programs for adb shell: push them to /data/local/tmp.
set(guest_tests ${PROJECT_SOURCE_DIR}/tests/runtime)
add_executable(venture_a32_smoke EXCLUDE_FROM_ALL tests/smoke.cpp)
target_link_libraries(venture_a32_smoke PRIVATE dynarmic)

add_executable(venture_a32_abi_tests EXCLUDE_FROM_ALL ${guest_tests}/a32_memory_main.cpp
  ${guest_tests}/core_a32_abi_test.cpp ${guest_tests}/libc_a32_test.cpp ${guest_tests}/zlib_a32_test.cpp
  ${guest_tests}/a32_signal_test.cpp)
target_link_libraries(venture_a32_abi_tests PRIVATE venture_runtime venture_hle doctest::doctest)
add_executable(venture_a32_loader_tests EXCLUDE_FROM_ALL ${guest_tests}/a32_memory_main.cpp ${guest_tests}/elf32_loader_test.cpp
  ${PROJECT_SOURCE_DIR}/src/runtime/java/elf_exports.cpp)
target_link_libraries(venture_a32_loader_tests PRIVATE venture_runtime venture_hle doctest::doctest miniz)
add_executable(venture_a32_memory_tests EXCLUDE_FROM_ALL ${guest_tests}/a32_memory_main.cpp ${guest_tests}/a32_memory_test.cpp)
target_link_libraries(venture_a32_memory_tests PRIVATE venture_runtime venture_hle doctest::doctest)
add_executable(venture_a32_cpu_tests EXCLUDE_FROM_ALL ${PROJECT_SOURCE_DIR}/tests/test_main.cpp ${guest_tests}/core_a32_cpu_test.cpp
  ${guest_tests}/invalidation_gate_test.cpp)
target_link_libraries(venture_a32_cpu_tests PRIVATE dynarmic venture_runtime venture_hle doctest::doctest)
# Linked statically, they run on any Linux with that CPU, GitHub's machines included.
option(VENTURE_ANDROID_STATIC_TESTS "Link the tests statically" OFF)
if(VENTURE_ANDROID_STATIC_TESTS)
  add_library(venture_test_log STATIC EXCLUDE_FROM_ALL tests/log.c)
  set_target_properties(venture_test_log PROPERTIES OUTPUT_NAME log ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/static)
  foreach(test venture_a32_cpu_tests venture_a32_memory_tests venture_a32_abi_tests venture_a32_loader_tests)
    add_dependencies(${test} venture_test_log)
    set_target_properties(${test} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
    target_link_directories(${test} BEFORE PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/static)
    target_link_options(${test} PRIVATE -static)
  endforeach()
endif()

# libventure_a32.so, and the stand-in an adapted game gets for each 32-bit
# library. Of the desktop's graphics only the GL command table and the 32-bit
# names of EGL objects are used; the driver is the device's.
include(${PROJECT_SOURCE_DIR}/src/runtime/gfx/Dependencies.cmake)
set(runtime ${PROJECT_SOURCE_DIR}/src/runtime)
set(generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_custom_command(OUTPUT ${generated}/gl_dispatch.cpp
  COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/codegen/gl_thunks.py
    --gl ${venture_gl_registry_SOURCE_DIR}/xml/gl.xml
    --egl ${venture_egl_registry_SOURCE_DIR}/api/egl.xml --output ${generated}
  DEPENDS ${PROJECT_SOURCE_DIR}/tools/codegen/gl_thunks.py
  VERBATIM)
enable_language(ASM)
add_library(venture_a32 SHARED entry.cpp android.cpp native_activity.cpp audio.cpp graphics.cpp vrapi.cpp openxr.cpp avatars.cpp platform.cpp more.cpp media.cpp driver_log.cpp display.cpp
  ${runtime}/hle/libandroid/assets.cpp ${runtime}/hle/libandroid/configuration.cpp
  ${runtime}/hle/libandroid/looper.cpp ${runtime}/hle/libandroid/input.cpp ${runtime}/hle/libandroid/choreographer.cpp
  ${runtime}/android/package_assets.cpp ${runtime}/android/handles32.cpp
  ${runtime}/android/looper.cpp ${runtime}/android/input.cpp
  ${runtime}/audio/miniaudio_impl.c ${runtime}/audio/audio.cpp ${runtime}/audio/output_mirror.cpp
  ${runtime}/hle/aaudio/aaudio.cpp ${runtime}/hle/opensles/opensles.cpp
  ${generated}/gl_dispatch.cpp ${runtime}/gfx/a32_handles.cpp
  ${runtime}/hle/vrapi/a32.cpp ${runtime}/hle/vrapi/integration.cpp ${runtime}/hle/openxr/a32.cpp
  ${runtime}/java/abi.cpp ${runtime}/java/jvm.cpp ${runtime}/java/guest_jni.cpp ${runtime}/java/jni32.cpp
  ${runtime}/java/native_bridge.cpp ${runtime}/java/elf_exports.cpp
  ${runtime}/platform/posix/java_host.cpp ${runtime}/platform/posix/java_entry.S)
target_include_directories(venture_a32 PRIVATE ${PROJECT_SOURCE_DIR}/src ${runtime})
target_include_directories(venture_a32 SYSTEM PRIVATE ${miniaudio_SOURCE_DIR}
  ${venture_vulkan_headers_SOURCE_DIR}/include ${venture_xr_headers_SOURCE_DIR}/include)
# The JDK's names for what the NDK's jni.h calls otherwise.
target_compile_definitions(venture_a32 PRIVATE VK_NO_PROTOTYPES
  MA_NO_DECODING MA_NO_ENCODING MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH MA_NO_ENGINE MA_NO_GENERATION
  MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_AAUDIO MA_ENABLE_OPENSL MA_ENABLE_NULL
  JNIEnv_=_JNIEnv JavaVM_=_JavaVM JNINativeInterface_=JNINativeInterface)
target_compile_options(venture_a32 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>)
set_target_properties(venture_a32 PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_libraries(venture_a32 PRIVATE venture_runtime venture_hle venture_common EGL GLESv3 android log ${CMAKE_DL_LIBS})
target_link_options(venture_a32 PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL)

add_library(venture_a32_stub SHARED stub.c)
set_target_properties(venture_a32_stub PROPERTIES C_VISIBILITY_PRESET hidden NO_SONAME ON)
target_link_libraries(venture_a32_stub PRIVATE venture_a32)

if(VENTURE_ANDROID_STATIC_TESTS)
  # Android's own functions are left out: registering names calls none.
  add_executable(venture_a32_start_tests EXCLUDE_FROM_ALL tests/start.cpp tests/device.cpp $<TARGET_OBJECTS:venture_a32>)
  target_include_directories(venture_a32_start_tests PRIVATE ${PROJECT_SOURCE_DIR}/src ${runtime})
  target_include_directories(venture_a32_start_tests SYSTEM PRIVATE
    ${venture_vulkan_headers_SOURCE_DIR}/include ${venture_xr_headers_SOURCE_DIR}/include)
  target_compile_definitions(venture_a32_start_tests PRIVATE VK_NO_PROTOTYPES)
  target_link_libraries(venture_a32_start_tests PRIVATE dynarmic venture_runtime venture_hle venture_common)
  add_dependencies(venture_a32_start_tests venture_test_log)
  set_target_properties(venture_a32_start_tests PROPERTIES POSITION_INDEPENDENT_CODE OFF)
  target_link_directories(venture_a32_start_tests BEFORE PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/static)
  target_link_options(venture_a32_start_tests PRIVATE -static -Wl,--unresolved-symbols=ignore-all -Wl,--wrap=dlopen,--wrap=dlsym)
endif()
