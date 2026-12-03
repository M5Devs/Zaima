add_executable(zaima_tests test_core.cpp)

target_compile_features(zaima_tests PRIVATE cxx_std_20)
target_link_libraries(zaima_tests PRIVATE Zaima::core)

add_test(NAME zaima_core COMMAND zaima_tests)

if(ZAIMA_BUILD_CLI)
  add_test(NAME zaima_cli_version COMMAND zaima-cli --version)
  add_test(NAME zaima_cli_info COMMAND zaima-cli --info)
endif()
