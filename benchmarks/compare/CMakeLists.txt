# Standalone comparison of PeakPulse's SPSC queue with two widely used
# single-producer, single-consumer queues. It is kept out of the main build so
# the library itself never depends on them.
#
#   cmake -S benchmarks/compare -B build/compare -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/compare
#   ./build/compare/peak_pulse_compare --runs 15 --json build/compare/results.json
cmake_minimum_required(VERSION 3.25)
project(PeakPulseCompare LANGUAGES CXX)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
# Pinned to exact commits so every run compiles the same competitor code.
# SOURCE_SUBDIR points at a folder that does not exist, so only the headers
# are downloaded and the projects' own tests and options stay out of this build.
FetchContent_Declare(
  rigtorp_spscqueue
  GIT_REPOSITORY https://github.com/rigtorp/SPSCQueue.git
  GIT_TAG cd49c7cb430fbb298d981c1793c0d46348c4c9d5 # v2.0.1
  SOURCE_SUBDIR do-not-build
)
FetchContent_Declare(
  moodycamel_readerwriterqueue
  GIT_REPOSITORY https://github.com/cameron314/readerwriterqueue.git
  GIT_TAG 8b2176698e9bdaba653cdc20c32b54737a934b47 # v1.0.7
  SOURCE_SUBDIR do-not-build
)
FetchContent_MakeAvailable(rigtorp_spscqueue moodycamel_readerwriterqueue)

find_package(Threads REQUIRED)

add_executable(peak_pulse_compare compare.cpp)
target_include_directories(
  peak_pulse_compare
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include
)
target_include_directories(
  peak_pulse_compare
  SYSTEM PRIVATE
    ${rigtorp_spscqueue_SOURCE_DIR}/include
    ${moodycamel_readerwriterqueue_SOURCE_DIR}
)
target_link_libraries(peak_pulse_compare PRIVATE Threads::Threads)
if(MSVC)
  target_compile_options(peak_pulse_compare PRIVATE /W4 /permissive- /wd4324)
else()
  target_compile_options(peak_pulse_compare PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()
target_compile_definitions(
  peak_pulse_compare
  PRIVATE PEAK_PULSE_COMPARE_BUILD_TYPE="$<CONFIG>"
)
