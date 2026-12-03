cmake_minimum_required(VERSION 3.20)

project(
  Zaima
  VERSION 0.1.0
  DESCRIPTION "All-in-one media conversion and compression tool"
  LANGUAGES CXX)

option(ZAIMA_BUILD_TESTS "Build the Zaima test suite" ON)
option(ZAIMA_BUILD_CLI "Build the zaima-cli executable" ON)
option(ZAIMA_BUILD_DESKTOP "Build the Zaima Qt 6 desktop GUI" OFF)
option(ZAIMA_BUILD_SHARED "Build libzaima as a shared library" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static core objects must be position independent so the same archive can be
# linked into shared libraries (JNI, Swift packages) and into the CLI.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_subdirectory(core)

if(ZAIMA_BUILD_CLI)
  add_subdirectory(cli)
endif()

if(ZAIMA_BUILD_DESKTOP)
  add_subdirectory(ui/desktop)
endif()

if(ZAIMA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
