cmake_minimum_required(VERSION 3.25)
project(PeakPulseMatchedLoad LANGUAGES CXX)
find_package(Threads REQUIRED)
add_executable(peak_pulse_matched_load main.cpp)
target_include_directories(peak_pulse_matched_load PRIVATE ../../include)
target_compile_features(peak_pulse_matched_load PRIVATE cxx_std_20)
set_target_properties(peak_pulse_matched_load PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(peak_pulse_matched_load PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
target_link_libraries(peak_pulse_matched_load PRIVATE Threads::Threads)
