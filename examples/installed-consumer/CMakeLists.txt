cmake_minimum_required(VERSION 3.25)
project(PeakPulseInstalledConsumer LANGUAGES CXX)

find_package(PeakPulseOrogenyCore 0.1.0 EXACT CONFIG REQUIRED)

add_executable(peak_pulse_consumer main.cpp)
target_link_libraries(peak_pulse_consumer PRIVATE peak_pulse::peak_pulse)

enable_testing()
add_test(NAME peak_pulse_installed_consumer COMMAND peak_pulse_consumer)
