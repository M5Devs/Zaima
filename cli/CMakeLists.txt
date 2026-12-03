add_executable(zaima-cli main.cpp)

target_compile_features(zaima-cli PRIVATE cxx_std_20)
target_link_libraries(zaima-cli PRIVATE Zaima::core)
