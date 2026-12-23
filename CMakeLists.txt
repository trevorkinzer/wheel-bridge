cmake_minimum_required(VERSION 3.20)
project(WheelBridge VERSION 0.9.1 LANGUAGES CXX)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  include(cmake/Linux.cmake)   # the PengVIn mod
  return()
endif()
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Wheel Bridge must be built for Windows x64.")
endif()

add_library(WheelBridge SHARED src/WheelBridge.cpp src/WheelMapping.h src/WheelHook.h src/WheelLink.h
  src/PedalLearn.h src/Ignition.h src/DriverInput.h src/ForceTiming.h src/Downshift.h src/Handbrake.h src/Latency.h src/Assists.h src/TyreFeel.h src/PadMenu.h src/FfbLimits.h src/LogiLeds.h src/Camera.h src/CameraKeys.h src/InputWatch.h src/Cabin.h src/LocalReport.h src/Drift2.h src/RoadFeel.h src/Session.h)
target_compile_features(WheelBridge PRIVATE cxx_std_17)
target_compile_definitions(WheelBridge PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
# Research recorders (Record ... actions, WheelResearch, NitroScan): developer builds only.
option(WB_RESEARCH "Include the research recorders" OFF)
if(WB_RESEARCH)
  target_compile_definitions(WheelBridge PRIVATE WB_RESEARCH=1)
endif()
target_link_libraries(WheelBridge PRIVATE dinput8 dxguid user32 gdi32 setupapi advapi32 psapi)
set_target_properties(WheelBridge PROPERTIES PREFIX "" SUFFIX ".asi")
if(MSVC)
  set_property(TARGET WheelBridge PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  target_link_options(WheelBridge PRIVATE -static -static-libgcc -static-libstdc++)
endif()

enable_testing()
foreach(suite IN ITEMS mapping link ignition driver_input downshift handbrake latency assists tyres padmenu limits leds inputwatch camera cabin report drift2 road contact session camera_keys sim cabin_wheel suspension susp_feel dash mouse_layout city stability ffb_tune hill clutch_shock bindings shift_overlap)
  add_executable(test_${suite} tests/test_${suite}.cpp)
  target_include_directories(test_${suite} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_features(test_${suite} PRIVATE cxx_std_17)
  add_test(NAME ${suite} COMMAND test_${suite})
endforeach()

add_executable(test_city_game tests/test_city_game.cpp)
target_include_directories(test_city_game PRIVATE src)
target_compile_features(test_city_game PRIVATE cxx_std_17)
target_compile_definitions(test_city_game PRIVATE UNICODE _UNICODE)
target_link_libraries(test_city_game PRIVATE dinput8 dxguid user32 gdi32 setupapi advapi32 psapi)
add_test(NAME city_game COMMAND test_city_game)

add_executable(test_gear_study tests/test_gear_study.cpp)
target_include_directories(test_gear_study PRIVATE src)
target_compile_features(test_gear_study PRIVATE cxx_std_17)
target_compile_definitions(test_gear_study PRIVATE UNICODE _UNICODE WB_RESEARCH=1)
target_link_libraries(test_gear_study PRIVATE dinput8 dxguid user32 gdi32 setupapi advapi32 psapi)
add_test(NAME gear_study COMMAND test_gear_study)

# Offline: replays a wheel research recording through the tyre model.
add_executable(tyre_replay tools/tyre_replay.cpp)
target_include_directories(tyre_replay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(tyre_replay PRIVATE cxx_std_17)
