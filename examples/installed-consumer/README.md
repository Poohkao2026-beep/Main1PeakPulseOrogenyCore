# Use an installed PeakPulse queue from CMake

This standalone example links the installed headers without using the PeakPulse
source tree as a subdirectory. Its test checks FIFO order, a rejected push to a
full queue, reuse of a freed slot, and the one-slot SPSC channel.

From the PeakPulse repository root, install the headers and package files:

```sh
cmake -S . -B build/package -DPEAK_PULSE_BUILD_TESTS=OFF -DPEAK_PULSE_BUILD_BENCHMARKS=OFF
cmake --install build/package --prefix "${PWD}/build/prefix"
```

Configure, build, and run the separate consumer:

```sh
cmake -S examples/installed-consumer -B build/consumer -DCMAKE_PREFIX_PATH="${PWD}/build/prefix"
cmake --build build/consumer --config Release
ctest --test-dir build/consumer -C Release --output-on-failure
```

In your own project:

```cmake
find_package(PeakPulseOrogenyCore 0.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE peak_pulse::peak_pulse)
```
