cmake_minimum_required(VERSION 3.25)
project(PeakPulsePackage LANGUAGES CXX)

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)
find_package(Threads REQUIRED)
set(PEAK_PULSE_BUILD_TESTS OFF CACHE BOOL "Build SDK tests")
set(PEAK_PULSE_BUILD_BENCHMARKS OFF CACHE BOOL "Build SDK benchmarks")
add_subdirectory(.. core)
target_link_libraries(peak_pulse INTERFACE Threads::Threads)
get_directory_property(peak_pulse_version DIRECTORY .. DEFINITION PROJECT_VERSION)
if(NOT peak_pulse_version)
  message(FATAL_ERROR "Could not read the PeakPulse project version")
endif()

set(destination "${CMAKE_INSTALL_LIBDIR}/cmake/PeakPulseOrogenyCore")
configure_package_config_file(PeakPulseOrogenyCoreConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/PeakPulseOrogenyCoreConfig.cmake"
  INSTALL_DESTINATION "${destination}")
write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/PeakPulseOrogenyCoreConfigVersion.cmake"
  VERSION "${peak_pulse_version}" COMPATIBILITY ExactVersion ARCH_INDEPENDENT)
install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/PeakPulseOrogenyCoreConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/PeakPulseOrogenyCoreConfigVersion.cmake"
  DESTINATION "${destination}")
