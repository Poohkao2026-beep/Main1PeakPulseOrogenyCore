cmake_minimum_required(VERSION 3.25)
project(PeakPulseAdversarial LANGUAGES CXX)
include(CTest)
find_package(Threads REQUIRED)

function(peak_pulse_adversarial name source)
  add_executable(${name} ${source})
  target_include_directories(${name} PRIVATE ../../include)
  target_compile_features(${name} PRIVATE cxx_std_20)
  set_target_properties(${name} PROPERTIES CXX_EXTENSIONS OFF)
  target_compile_options(${name} PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX;/wd4324>)
  target_link_libraries(${name} PRIVATE Threads::Threads)
endfunction()

# No heap allocation on any push or pop once the queues and threads exist.
peak_pulse_adversarial(peak_pulse_alloc_guard alloc_guard.cpp)
add_test(NAME peak_pulse_alloc_guard COMMAND peak_pulse_alloc_guard)
set_tests_properties(peak_pulse_alloc_guard PROPERTIES TIMEOUT 60)

# The guard itself must fire: this build allocates on purpose and must abort.
peak_pulse_adversarial(peak_pulse_alloc_guard_self_test alloc_guard.cpp)
target_compile_definitions(peak_pulse_alloc_guard_self_test PRIVATE PEAK_PULSE_ALLOC_GUARD_SELF_TEST)
add_test(NAME peak_pulse_alloc_guard_self_test COMMAND peak_pulse_alloc_guard_self_test)
set_tests_properties(peak_pulse_alloc_guard_self_test PROPERTIES WILL_FAIL TRUE TIMEOUT 60)

# Twice as many threads as CPUs. The full run in benchmarks/vm_audit_report.md
# uses --ops 100000000; CI runs a short one.
peak_pulse_adversarial(peak_pulse_oversubscribed oversubscribed.cpp)
add_test(NAME peak_pulse_oversubscribed
         COMMAND peak_pulse_oversubscribed --mode both --threads-per-cpu 2 --ops 2000000 --stall-sec 30)
set_tests_properties(peak_pulse_oversubscribed PROPERTIES TIMEOUT 300)
