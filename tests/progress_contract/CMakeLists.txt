cmake_minimum_required(VERSION 3.25)
project(PeakPulseProgressContract LANGUAGES CXX)
include(CTest)
find_package(Threads REQUIRED)

# Clang 18 compiles std::atomic<std::size_t>::is_lock_free() to a call to
# __atomic_is_lock_free, which lives in libatomic; newer Clang and GCC fold it.
# Link libatomic only on toolchains that need it.
include(CheckCXXSourceCompiles)
set(PEAK_PULSE_ATOMIC_PROBE [=[
#include <atomic>
#include <cstddef>
int main() {
  std::atomic<std::size_t> value{0};
  return value.is_lock_free() ? 0 : 1;
}
]=])
check_cxx_source_compiles("${PEAK_PULSE_ATOMIC_PROBE}" PEAK_PULSE_ATOMIC_WITHOUT_LIBATOMIC)
set(PEAK_PULSE_ATOMIC_LIBS "")
if(NOT PEAK_PULSE_ATOMIC_WITHOUT_LIBATOMIC)
  set(CMAKE_REQUIRED_LIBRARIES atomic)
  check_cxx_source_compiles("${PEAK_PULSE_ATOMIC_PROBE}" PEAK_PULSE_ATOMIC_WITH_LIBATOMIC)
  unset(CMAKE_REQUIRED_LIBRARIES)
  if(NOT PEAK_PULSE_ATOMIC_WITH_LIBATOMIC)
    message(FATAL_ERROR "std::atomic<std::size_t>::is_lock_free() does not link, even with libatomic")
  endif()
  set(PEAK_PULSE_ATOMIC_LIBS atomic)
endif()
add_executable(peak_pulse_progress_contract progress.cpp)
target_include_directories(peak_pulse_progress_contract PRIVATE ../../include)
target_compile_features(peak_pulse_progress_contract PRIVATE cxx_std_20)
set_target_properties(peak_pulse_progress_contract PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(peak_pulse_progress_contract PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX;/wd4324>)
add_test(NAME peak_pulse_progress_contract COMMAND peak_pulse_progress_contract)
set_tests_properties(peak_pulse_progress_contract PROPERTIES TIMEOUT 20)
target_link_libraries(peak_pulse_progress_contract PRIVATE Threads::Threads ${PEAK_PULSE_ATOMIC_LIBS})

add_executable(peak_pulse_spsc_contract spsc.cpp)
target_include_directories(peak_pulse_spsc_contract PRIVATE ../../include)
target_compile_features(peak_pulse_spsc_contract PRIVATE cxx_std_20)
set_target_properties(peak_pulse_spsc_contract PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(peak_pulse_spsc_contract PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
  $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX;/wd4324>)
target_link_libraries(peak_pulse_spsc_contract PRIVATE Threads::Threads ${PEAK_PULSE_ATOMIC_LIBS})
add_test(NAME peak_pulse_spsc_contract COMMAND peak_pulse_spsc_contract)
set_tests_properties(peak_pulse_spsc_contract PROPERTIES TIMEOUT 60)
