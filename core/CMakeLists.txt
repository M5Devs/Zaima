option(ZAIMA_ENABLE_VIPS "Enable the libvips image backend" ON)
option(ZAIMA_ENABLE_FFMPEG "Enable the FFmpeg media backend" ON)

set(ZAIMA_CORE_SOURCES
  src/eco_mode.cpp
  src/job.cpp
  src/system_caps.cpp
  src/zaima.cpp)

if(ZAIMA_ENABLE_VIPS)
  list(APPEND ZAIMA_CORE_SOURCES src/image_engine.cpp)
else()
  list(APPEND ZAIMA_CORE_SOURCES src/image_engine_stub.cpp)
endif()

if(ZAIMA_ENABLE_FFMPEG)
  list(APPEND ZAIMA_CORE_SOURCES src/media_engine.cpp)
else()
  list(APPEND ZAIMA_CORE_SOURCES src/media_engine_stub.cpp)
endif()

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

target_compile_definitions(
  zaima_core
  PRIVATE ZAIMA_BUILDING_LIBRARY
          ZAIMA_VERSION_STRING="${PROJECT_VERSION}"
          ZAIMA_ENABLE_VIPS=$<BOOL:${ZAIMA_ENABLE_VIPS}>
          ZAIMA_ENABLE_FFMPEG=$<BOOL:${ZAIMA_ENABLE_FFMPEG}>)

find_package(Threads REQUIRED)
target_link_libraries(zaima_core PUBLIC Threads::Threads)

# libvips and FFmpeg are implementation details: their headers and libraries
# stay private to the core and never leak into zaima.h or the native front ends.
if(ZAIMA_ENABLE_VIPS OR ZAIMA_ENABLE_FFMPEG)
  find_package(PkgConfig REQUIRED)
endif()

if(ZAIMA_ENABLE_VIPS)
  pkg_check_modules(VIPS REQUIRED IMPORTED_TARGET vips)
  target_link_libraries(zaima_core PRIVATE PkgConfig::VIPS)
endif()

if(ZAIMA_ENABLE_FFMPEG)
  pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
                    libavformat
                    libavcodec
                    libavutil
                    libswscale
                    libswresample)
  target_link_libraries(zaima_core PRIVATE PkgConfig::FFMPEG)
endif()
