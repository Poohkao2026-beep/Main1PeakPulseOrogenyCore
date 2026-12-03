cmake_minimum_required(VERSION 3.25)
project(PeakPulseProgressContract LANGUAGES CXX)
include(CTest)
find_package(Threads REQUIRED)
add_executable(peak_pulse_progress_contract progress.cpp)
target_include_directories(peak_pulse_progress_contract PRIVATE ../../include)
target_compile_features(peak_pulse_progress_contract PRIVATE cxx_std_20)
set_target_properties(peak_pulse_progress_contract PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(peak_pulse_progress_contract PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX;/wd4324>)
add_test(NAME peak_pulse_progress_contract COMMAND peak_pulse_progress_contract)
set_tests_properties(peak_pulse_progress_contract PROPERTIES TIMEOUT 20)
target_link_libraries(peak_pulse_progress_contract PRIVATE Threads::Threads)

add_executable(peak_pulse_spsc_contract spsc.cpp)
target_include_directories(peak_pulse_spsc_contract PRIVATE ../../include)
target_compile_features(peak_pulse_spsc_contract PRIVATE cxx_std_20)
set_target_properties(peak_pulse_spsc_contract PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(peak_pulse_spsc_contract PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX;/wd4324>)
target_link_libraries(peak_pulse_spsc_contract PRIVATE Threads::Threads)
add_test(NAME peak_pulse_spsc_contract COMMAND peak_pulse_spsc_contract)
set_tests_properties(peak_pulse_spsc_contract PROPERTIES TIMEOUT 60)
