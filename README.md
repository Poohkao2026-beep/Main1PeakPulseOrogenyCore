# PeakPulse Orogeny Core

[![CI](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions/workflows/ci.yml/badge.svg)](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions/workflows/ci.yml)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.cppreference.com/w/cpp/20)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-green.svg)](https://cmake.org/)
[![License: MIT](https://img.shields.io/badge/License-MIT-brightgreen.svg)](LICENSE)

Bounded, allocation-free queues for passing messages between threads, in one
header-only C++20 library: an MPMC queue for many producers and consumers, and
an [SPSC queue](docs/spsc.md) for exactly one of each. When a queue is full or
empty it says so immediately, and your code decides whether to retry, drop, or
back off.

**What is verified, on every push:**

- Exactly-once delivery of 10 million items through a 4-producer, 4-consumer queue.
- FIFO order, wraparound, full and empty states, and that every element is destroyed exactly once.
- Clean runs under ThreadSanitizer, AddressSanitizer and UBSan on Linux.
- Builds and tests with GCC on Linux and MSVC on Windows.
- `find_package` from an installed copy that has been moved to a different directory.

**What it does not claim:** the MPMC queue is not strictly lock-free (see
[Queue design](#queue-design)), and the checked-in benchmark figures are not a
performance claim.

## Use it

```cpp
#include <peak_pulse/ring_buffer.hpp>

#include <cstdio>
#include <thread>

int main() {
  peak_pulse::MpmcRingBuffer<int, 1024> queue;  // capacity: power of two, >= 2

  std::jthread producer([&] {
    for (int i = 0; i < 100'000; ++i) {
      while (!queue.try_push(i)) {
        std::this_thread::yield();  // full: your choice to retry, drop, or back off
      }
    }
  });

  long long sum = 0;
  for (int received = 0; received < 100'000;) {
    if (auto value = queue.try_pop()) {  // std::optional<int>; empty when nothing is ready
      sum += *value;
      ++received;
    }
  }
  std::printf("sum=%lld\n", sum);  // sum=4999950000
}
```

From CMake, after [installing](examples/installed-consumer/README.md) the library:

```cmake
find_package(PeakPulseOrogenyCore 0.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE peak_pulse::peak_pulse)
```

## Build and test

Requirements: CMake 3.25+, a C++20 compiler (GCC 12+, Clang 15+, or MSVC
19.34+), and Git if CMake needs to fetch dependencies. CMake uses available
packages or fetches GoogleTest 1.15.2 and Google Benchmark 1.8.3.

```sh
cmake --preset dev
cmake --build --preset dev --config Debug
ctest --preset dev -C Debug --output-on-failure --no-tests=error
```

The explicit configuration also works with multi-config generators such as
Visual Studio. The suite covers FIFO order, full and empty states, wraparound,
element lifetime, and delivery in a 10-million-item MPMC stress test. It also
runs the [progress-contract tests](docs/product-verification.md) for both queues
and a performance-harness smoke test that checks JSON output.

| Preset | Purpose |
| --- | --- |
| `dev` | Debug build for development |
| `asan` | AddressSanitizer and UndefinedBehaviorSanitizer |
| `tsan` | ThreadSanitizer, run separately from ASan |
| `release` | Optimized build, with LTO where supported |

Sanitizer support depends on the compiler and platform. TSan is not available
with MSVC; CI runs the `asan` and `tsan` presets on Linux. See the
[Actions results](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions) for checks on specific commits.

## Queue design

The queue is a bounded array in the style of Dmitry Vyukov's MPMC design.
Per-slot sequence numbers distinguish claims and publications across laps.
Capacity must be a power of two and at least two: a one-slot queue cannot
distinguish a full slot from one free for the next lap.

`try_push` and `try_pop` report full and empty without waiting on a condition
variable. The caller chooses whether to retry, drop, or back off. Queue storage
is preallocated; the queue itself does not allocate on push or pop.
**The queue is not strictly lock-free:** a producer paused after claiming a
slot and before publishing it can delay consumers. The project does not claim
real-time deadlines.

## Performance harness

`peak_pulse_perf` compares the ring buffer with a `std::mutex` and `std::deque`
baseline. Fixed-count runs check for missing and duplicate IDs as well as
counts and XOR checksums. Timed warmups only check aggregate counts and XOR.
A failed validation invalidates the run.

```sh
cmake --preset release
cmake --build --preset release --config Release
mkdir -p build/release/measurements
./build/release/peak_pulse_perf \
  --scenario all --producers 4 --consumers 4 --capacity 1024 \
  --items 100000 --duration-sec 5 --warmup-sec 2 --repetitions 30 \
  --seed 42 --json build/release/measurements/perf-results.json --csv build/release/measurements/perf-results.csv
```

For Windows, follow the [PowerShell steps](docs/benchmarking.md#recommended-collection-procedure),
which select the right executable for both Visual Studio and Ninja.

To plot the output:

```sh
python -m pip install -r tools/requirements.txt
python tools/plot_perf.py build/release/measurements/perf-results.json --output-dir build/release/measurements/img
```

The checked-in figures demonstrate the measurement and plotting pipeline.
They are from a short, unpinned run on one Windows machine and are not a
general performance claim. Use optimized, non-sanitized builds for comparisons
and see the [benchmark methodology](docs/benchmarking.md).

## Roadmap

The library is the first layer of a larger planned system. None of the items
below has shipped.

- [ ] Fixed-size block memory pool with an ABA-safe free list
- [ ] Telemetry message types and ingestion
- [ ] 3D structure-of-arrays grid and stress-propagation model with numerical validation
- [ ] Worker pool, simulation loop, and graceful drain
- [ ] A benchmark regression gate on pinned hardware

## License

Released under the [MIT License](LICENSE).
