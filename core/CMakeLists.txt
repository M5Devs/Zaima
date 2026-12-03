set(ZAIMA_CORE_SOURCES
  src/eco_mode.cpp
  src/image_engine.cpp
  src/job.cpp
  src/media_engine.cpp
  src/system_caps.cpp
  src/zaima.cpp)

if(ZAIMA_BUILD_SHARED)
  add_library(zaima_core SHARED ${ZAIMA_CORE_SOURCES})
  target_compile_definitions(zaima_core PUBLIC ZAIMA_SHARED)
else()
  add_library(zaima_core STATIC ${ZAIMA_CORE_SOURCES})
  target_compile_definitions(zaima_core PUBLIC ZAIMA_STATIC)
endif()

add_library(Zaima::core ALIAS zaima_core)

set_target_properties(
  zaima_core
  PROPERTIES OUTPUT_NAME zaima
             CXX_VISIBILITY_PRESET hidden
             VISIBILITY_INLINES_HIDDEN ON
             VERSION ${PROJECT_VERSION}
             SOVERSION ${PROJECT_VERSION_MAJOR})

target_compile_features(zaima_core PUBLIC cxx_std_20)

target_include_directories(
  zaima_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                    $<INSTALL_INTERFACE:include>)

target_compile_definitions(zaima_core
                           PRIVATE ZAIMA_BUILDING_LIBRARY
                                   ZAIMA_VERSION_STRING="${PROJECT_VERSION}")

find_package(Threads REQUIRED)
target_link_libraries(zaima_core PUBLIC Threads::Threads)

# libvips is an implementation detail: its headers and libraries stay private to
# the core, never leaking into zaima.h or the native front ends.
find_package(PkgConfig REQUIRED)
pkg_check_modules(VIPS REQUIRED IMPORTED_TARGET vips)
target_link_libraries(zaima_core PRIVATE PkgConfig::VIPS)

# FFmpeg libav* is likewise private to core/src/media_engine.cpp.
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
                  libavformat
                  libavcodec
                  libavutil
                  libswscale
                  libswresample)
target_link_libraries(zaima_core PRIVATE PkgConfig::FFMPEG)
