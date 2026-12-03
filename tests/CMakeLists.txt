add_executable(zaima_tests test_core.cpp)
target_compile_features(zaima_tests PRIVATE cxx_std_20)
target_link_libraries(zaima_tests PRIVATE Zaima::core)

add_executable(zaima_stub_tests test_stub.cpp)
target_compile_features(zaima_stub_tests PRIVATE cxx_std_20)
target_compile_definitions(
  zaima_stub_tests
  PRIVATE ZAIMA_TEST_VIPS_ENABLED=$<BOOL:${ZAIMA_ENABLE_VIPS}>
          ZAIMA_TEST_FFMPEG_ENABLED=$<BOOL:${ZAIMA_ENABLE_FFMPEG}>)
target_link_libraries(zaima_stub_tests PRIVATE Zaima::core)

add_test(NAME zaima_core COMMAND zaima_tests)
add_test(NAME zaima_stub COMMAND zaima_stub_tests)

if(ZAIMA_ENABLE_VIPS)
  add_executable(zaima_job_tests test_job.cpp)
  target_compile_features(zaima_job_tests PRIVATE cxx_std_20)
  target_link_libraries(zaima_job_tests PRIVATE Zaima::core)
  add_test(NAME zaima_job COMMAND zaima_job_tests)
endif()

if(ZAIMA_ENABLE_FFMPEG)
  add_executable(zaima_media_tests test_media.cpp)
  target_compile_features(zaima_media_tests PRIVATE cxx_std_20)
  target_link_libraries(zaima_media_tests PRIVATE Zaima::core)
  add_test(NAME zaima_media COMMAND zaima_media_tests)
endif()

if(ZAIMA_BUILD_CLI)
  add_test(NAME zaima_cli_version COMMAND zaima-cli --version)
  add_test(NAME zaima_cli_info COMMAND zaima-cli --info)
endif()

if(ZAIMA_BUILD_DESKTOP AND ZAIMA_ENABLE_VIPS)
  find_package(Qt6 REQUIRED COMPONENTS Core)

  add_executable(
    zaima_desktop_tests
    test_desktop_worker.cpp
    ${CMAKE_SOURCE_DIR}/ui/desktop/JobWorker.cpp
    ${CMAKE_SOURCE_DIR}/ui/desktop/JobWorker.h
    ${CMAKE_SOURCE_DIR}/ui/desktop/DesktopTypes.h)
  set_target_properties(zaima_desktop_tests PROPERTIES AUTOMOC ON)
  target_include_directories(zaima_desktop_tests PRIVATE ${CMAKE_SOURCE_DIR}/ui/desktop)
  target_compile_features(zaima_desktop_tests PRIVATE cxx_std_20)
  target_link_libraries(zaima_desktop_tests PRIVATE Qt6::Core Zaima::core)
  add_test(NAME zaima_desktop_worker COMMAND zaima_desktop_tests)

  add_test(NAME zaima_desktop_smoke COMMAND zaima-desktop --smoke-test)
  set_tests_properties(zaima_desktop_smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
