# PeakPulse Orogeny Core

[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.cppreference.com/w/cpp/20)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-green.svg)](https://cmake.org/)
[![License: MIT](https://img.shields.io/badge/License-MIT-brightgreen.svg)](LICENSE)

PeakPulse Orogeny Core is an early-stage C++20 library for passing messages
through a bounded multi-producer/multi-consumer (MPMC) ring buffer. It includes
GoogleTest unit and stress tests and a benchmark harness with JSON and CSV
output. The long-term goal is to model 3D geological stress propagation and feed
the simulation with telemetry. The simulation and ingestion pipeline are not
implemented today.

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
runs a performance-harness smoke test that checks JSON output.

| Preset | Purpose |
| --- | --- |
| `dev` | Debug build for development |
| `asan` | AddressSanitizer and UndefinedBehaviorSanitizer |
| `tsan` | ThreadSanitizer, run separately from ASan |
| `release` | Optimized build, with LTO where supported |

Sanitizer support depends on the compiler and platform. TSan is not available
with MSVC; use a supported Linux toolchain. See the
[Actions results](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions) for checks on specific commits, and the
[installed CMake example](examples/installed-consumer/README.md) to consume the
library outside this source tree.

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
baseline. It checks delivered counts and checksums and marks a mismatch invalid.
These aggregate checks detect many delivery errors but are not proof that each
individual item was delivered exactly once.

```sh
cmake --preset release
cmake --build --preset release --config Release
./build/release/peak_pulse_perf \
  --scenario all --producers 4 --consumers 4 --capacity 1024 \
  --items 100000 --duration-sec 5 --warmup-sec 2 --repetitions 30 \
  --seed 42 --json docs/perf-results.json --csv docs/perf-results.csv
```

On Windows with the Visual Studio generator, the executable is
`build/release/Release/peak_pulse_perf.exe`. With a single-config generator
such as Ninja, omit the inner `Release/` directory.

To plot the output:

```sh
python -m pip install -r tools/requirements.txt
python tools/plot_perf.py docs/perf-results.json --output-dir docs/img
```

The checked-in figures demonstrate the measurement and plotting pipeline.
They are from a short, unpinned run on one Windows machine and are not a
general performance claim. Use optimized, non-sanitized builds for comparisons
and see the [benchmark methodology](docs/benchmarking.md).

## Roadmap

- [ ] Fixed-size block memory pool with an ABA-safe free list
- [ ] Telemetry message types and ingestion
- [ ] 3D structure-of-arrays grid and stress-propagation model with numerical validation
- [ ] Worker pool, simulation loop, and graceful drain
- [ ] Broader sanitizer coverage and a benchmark regression gate

## License

Released under the [MIT License](LICENSE).
