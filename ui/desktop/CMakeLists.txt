set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_executable(
  zaima-desktop
  main.cpp
  MainWindow.cpp
  MainWindow.h
  JobWorker.cpp
  JobWorker.h
  DesktopTypes.h)

target_compile_features(zaima-desktop PRIVATE cxx_std_20)
target_link_libraries(zaima-desktop PRIVATE Qt6::Widgets Zaima::core)

set_target_properties(zaima-desktop PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON)
