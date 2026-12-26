<p align="center"><img src=".github/brand/banner.png" alt="PeakPulse Core: bounded C++20 queues for passing messages between threads" width="100%"></p>

# PeakPulse Orogeny Core

[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.cppreference.com/w/cpp/20)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-green.svg)](https://cmake.org/)
[![License: MIT](https://img.shields.io/badge/License-MIT-brightgreen.svg)](LICENSE)
[![Verify](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions/workflows/verify.yml/badge.svg?branch=main)](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions/workflows/verify.yml)
[![Release](https://img.shields.io/github/v/release/Poohkao2026-beep/Main1PeakPulseOrogenyCore?include_prereleases&label=release)](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/releases)

PeakPulse is a header-only C++20 library of two bounded queues for passing
messages between threads: `SpscRingBuffer` for one producer and one consumer,
and `MpmcRingBuffer` for several of each. Both report full and empty instead
of blocking, so your code can decide whether to retry, drop, or back off, and
neither allocates on push or pop. Every claim below is tied to its evidence in
[claims and evidence](docs/claims.md). The latest version is
[0.1.0](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/releases/tag/v0.1.0),
an early pre-release. Telemetry ingestion and a 3D geological simulation are
planned, not shipped.

## Use it

The library is header-only: add `include/` to your include path, compile as
C++20 and link your platform's thread library.

```cpp
#include <peak_pulse/spsc_ring_buffer.hpp>

#include <cstdio>
#include <thread>

int main() {
  peak_pulse::SpscRingBuffer<int, 64> queue;  // one producer, one consumer

  std::thread producer([&queue] {
    for (int i = 1; i <= 1000; ++i) {
      while (!queue.try_push(i)) std::this_thread::yield();  // full
    }
  });

  long long sum = 0;
  for (int received = 0; received < 1000;) {
    int value = 0;
    if (queue.try_pop(value)) {
      sum += value;
      ++received;
    } else {
      std::this_thread::yield();  // empty
    }
  }
  producer.join();
  std::printf("%lld\n", sum);  // 500500
}
```

For several producers or consumers, use `MpmcRingBuffer` from
`<peak_pulse/ring_buffer.hpp>`; its `try_pop` returns a `std::optional`. To
consume the library through CMake, see the
[installed example](examples/installed-consumer/README.md).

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

To run everything CI runs, in one command:

```sh
python3 tools/verify.py run --all
```

That builds and tests Release, ASan with UBSan, and TSan, then runs a
mutation check for each queue: it weakens the publication store from `release`
to `relaxed` and requires the tests to fail with a ThreadSanitizer data race.
A green run therefore shows the tests can catch the bug they were written
for, not only that they pass. See [verification](docs/verification.md) for
what each check proves and what it does not.

This project was built largely with AI tools. GitHub Copilot is credited on the
commit that published the many-to-many queue, and Claude wrote parts of both
queues and much of the tests, tools and docs. The commit history records it. The
contract now reserves the queue code for Poohkao; coding agents may change
tests, tools and docs. See
[working with coding agents](docs/agent-contract.md).

Sanitizer support depends on the compiler and platform. TSan is not available
with MSVC; use GCC or Clang on Linux, or Apple Clang on macOS. See the
[Actions results](https://github.com/Poohkao2026-beep/Main1PeakPulseOrogenyCore/actions) for checks on specific commits, and the
[installed CMake example](examples/installed-consumer/README.md) to consume the
library outside this source tree.

## Queue design

`SpscRingBuffer` is a bounded ring for exactly one producer and one consumer.
Each side caches the other's index and reads it again only when the queue
looks full or empty, and each call takes a bounded number of steps. See
[the SPSC guide](docs/spsc.md).

`MpmcRingBuffer` is a bounded array in the style of Dmitry Vyukov's MPMC design.
Per-slot sequence numbers distinguish claims and publications across laps.
Capacity must be a power of two and at least two: a one-slot queue cannot
distinguish a full slot from one free for the next lap.

`try_push` and `try_pop` report full and empty without waiting on a condition
variable. The caller chooses whether to retry, drop, or back off. Queue storage
is preallocated; the queue itself does not allocate on push or pop.
**The MPMC queue is not strictly lock-free:** a producer paused after claiming a
slot and before publishing it can delay consumers. The project does not claim
real-time deadlines.

## Measured results

One full run on 13 December 2026 at commit `e4f2b55`. Every repetition
validated delivery (counts, XOR checksum, and per-ID uniqueness for
fixed-count runs). Raw files, commands and caveats are in
[`benchmarks/results/linux-x86_64-2026-12-13`](benchmarks/results/linux-x86_64-2026-12-13/README.md).

| Setup | MPMC vs mutex tables | SPSC vs MPMC table |
| --- | --- | --- |
| Machine | Intel Xeon @ 2.30 GHz, 4 vCPUs, KVM guest on a shared cloud host, Linux 6.18 | Same |
| Compiler and flags | GCC 13.3.0, `release` preset: `-O3 -DNDEBUG`, LTO on, no `-march` | GCC 13.3.0, CMake `Release`: `-O3 -DNDEBUG`, no LTO, no `-march` |
| Program | `peak_pulse_perf --scenario all` | `peak_pulse_spsc_pair` |
| Payload | 16-byte item: 64-bit ID and 64-bit send time | `std::uint64_t` (8 bytes) |
| Capacity | 1,024 slots | 1,024 slots |
| Threads | The topologies in each table, up to 2 producers and 2 consumers; pinned with `--pin` | 1 producer, 1 consumer; not pinned |
| Waiting on full or empty | `std::this_thread::yield()` | `std::this_thread::yield()` |
| Repetitions | 30 runs of 2 s, each after a 1 s warmup | 7 alternating SPSC/MPMC pairs of 10 million items |

Runs with more threads than vCPUs were not measured, because they would
time the scheduler rather than the queue.

**Throughput, median of 30 runs (million items/s, 95% bootstrap CI)**

| Topology | PeakPulse MPMC ring | `std::mutex` + `std::deque` | Ratio |
| --- | ---: | ---: | ---: |
| 1 producer, 1 consumer | **4.66** (4.52–4.86) | 3.27 (3.14–3.34) | 1.43× |
| 2 producers, 1 consumer | 4.32 (4.19–4.85) | **5.50** (4.98–5.72) | 0.78× |
| 2 producers, 2 consumers | 2.43 (2.33–2.52) | 2.41 (2.37–2.57) | 1.01× |

**Tail latency at 50% of measured throughput (open loop, p99, microseconds)**

> These latencies were measured from when each item was sent, over about 10 ms per load, and so leave out the delays that held a producer back (coordinated omission). They understate the tail for both queues. The harness now measures from when each item was due, over a full second, and on the same kind of VM the ring's p99 at half load is about 0.8 ms; see [the methodology](docs/benchmarking.md) and the [December 2026 audit](benchmarks/vm_audit_report.md). The table is kept as measured until a full rerun replaces it.

| Topology | PeakPulse MPMC ring | `std::mutex` + `std::deque` |
| --- | ---: | ---: |
| 1 producer, 1 consumer | **30.8** | 66.6 |
| 2 producers, 1 consumer | **17.9** | 236.5 |
| 2 producers, 2 consumers | **41.7** | 82.4 |

**SPSC vs MPMC, one sender and one receiver (7 pairs of 10 million items)**

| Queue | Median million items/s | Range |
| --- | ---: | ---: |
| `SpscRingBuffer` | **103.9** | 78.3–132.5 |
| MPMC ring | 11.2 | 8.0–13.1 |

What this shows on this machine: the dedicated SPSC queue moves about 9×
more items than the general MPMC ring for one producer and one consumer.
Against a mutex, the MPMC ring wins on one-to-one throughput, but not with two
producers feeding one consumer, where the mutex baseline does better. Don't
compare tail latency from the table above: it came from the older method.
The same commit passed the full test suite under ThreadSanitizer. The run is
on a shared VM with wide spread, so treat it as one reproducible data point,
not a guarantee.

**Against other SPSC queues.** [`benchmarks/compare`](benchmarks/compare/README.md)
times `SpscRingBuffer` against `rigtorp::SPSCQueue` and
`moodycamel::ReaderWriterQueue`. On one shared 4-vCPU VM it moved fewer items
per second than both with GCC, and round-trip times overlapped; the
[raw results](benchmarks/results/compare-linux-x86_64-2026-12-23/README.md)
list what the run does and does not show.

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

- [ ] Fixed-size block memory pool with an ABA-safe free list
- [ ] Telemetry message types and ingestion
- [ ] 3D structure-of-arrays grid and stress-propagation model with numerical validation
- [ ] Worker pool, simulation loop, and graceful drain
- [x] Sanitizer and mutation checks on every pull request, with GCC and Clang
- [x] SPSC memory orders shown necessary by GenMC at small bounds, and hot-path assembly checked on x86-64 and ARM64 ([memory model](docs/memory-model.md))
- [ ] GenMC proof for the MPMC queue
- [ ] Benchmark regression gate on a pinned, idle runner

## Contributing

Bug reports and test cases are welcome; see [CONTRIBUTING.md](CONTRIBUTING.md).
For security problems, see [SECURITY.md](SECURITY.md).

## License

Released under the [MIT License](LICENSE).
