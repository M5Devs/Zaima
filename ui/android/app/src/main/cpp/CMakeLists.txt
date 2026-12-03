cmake_minimum_required(VERSION 3.22)

project(Zaima VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_compile_options(-Wall -Wextra -Wpedantic)

# The Android build can link a prebuilt FFmpeg static sysroot. Without one,
# core still provides version, system caps, job lifecycle and cancellation, and
# returns ZAIMA_ERR_UNSUPPORTED for media tasks.
set(ZAIMA_BUILD_TESTS OFF CACHE BOOL "Zaima tests")
set(ZAIMA_BUILD_CLI OFF CACHE BOOL "Zaima CLI")
set(ZAIMA_BUILD_DESKTOP OFF CACHE BOOL "Zaima desktop")
set(ZAIMA_BUILD_SHARED OFF CACHE BOOL "Zaima shared core")
set(ZAIMA_ENABLE_VIPS OFF CACHE BOOL "Zaima libvips backend")
set(ZAIMA_ANDROID_FFMPEG_ROOT "" CACHE PATH "Prebuilt Android FFmpeg sysroot")

if(ZAIMA_ANDROID_FFMPEG_ROOT)
  set(ZAIMA_ENABLE_FFMPEG ON CACHE BOOL "Zaima FFmpeg backend" FORCE)
  set(ZAIMA_ENABLE_IMAGE_FFMPEG ON CACHE BOOL "Zaima FFmpeg image backend" FORCE)
  add_library(zaima_ffmpeg INTERFACE)
  target_include_directories(zaima_ffmpeg INTERFACE
                             "${ZAIMA_ANDROID_FFMPEG_ROOT}/include")
  target_link_libraries(
    zaima_ffmpeg
    INTERFACE "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libavformat.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libavcodec.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libswresample.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libswscale.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libavutil.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libx264.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libmp3lame.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libvpx.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libaom.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libwebp.a"
              "${ZAIMA_ANDROID_FFMPEG_ROOT}/lib/libsharpyuv.a"
              z android log mediandk camera2ndk m dl)
  set(ZAIMA_FFMPEG_TARGET zaima_ffmpeg CACHE STRING "Zaima FFmpeg target" FORCE)
else()
  set(ZAIMA_ENABLE_FFMPEG OFF CACHE BOOL "Zaima FFmpeg backend" FORCE)
  set(ZAIMA_ENABLE_IMAGE_FFMPEG OFF CACHE BOOL "Zaima FFmpeg image backend" FORCE)
endif()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../core
                 ${CMAKE_CURRENT_BINARY_DIR}/zaima_core)

option(ZAIMA_JNI_TEST_HOOKS "Expose the JNI callback probe to instrumentation tests" OFF)

add_library(zaima_jni SHARED zaima_jni.cpp)
target_compile_features(zaima_jni PRIVATE cxx_std_20)
target_link_libraries(zaima_jni PRIVATE zaima_core log)

if(ZAIMA_JNI_TEST_HOOKS)
  target_compile_definitions(zaima_jni PRIVATE ZAIMA_JNI_TEST_HOOKS=1)
endif()
