# PeakPulse Core: product verification

## Choose the queue by thread ownership

| Queue | Participants | Progress contract |
| --- | --- | --- |
| [`SpscRingBuffer`](spsc.md) | One producer, one consumer | No locks, reservation gaps, or retries inside either try operation on supported targets |
| `MpmcRingBuffer` | Multiple producers and consumers | A stalled slot owner can delay successful FIFO progress |

## What the MPMC queue guarantees

This is a bounded, preallocated C++20 MPMC ring with a try-style API. On the measured x86-64 host, its index and sequence atomics report lock-free. **That does not make the queue strictly lock-free.** A producer advances the reservation index, constructs the value, and then publishes the slot. If it stalls before publication, later producers may complete, but consumers can’t skip the unpublished head. A consumer can likewise delay reuse by pausing after reservation and before releasing the slot.

Treat a failed try call as “not available now,” not a proof that the entire queue is empty or full. In the two-slot producer test, a later push has already returned success when pop returns no item. A standard linearizable FIFO contract in which failure means “no items exist” cannot explain that observation. The API may still return promptly with failure; the counterexample is about successful enqueue/dequeue progress. Initialization and destruction are not safe to race with workers. Queue storage does not allocate on the hot path; a value’s constructors or destructor may allocate or perform other work.

## Build a consumer as a separate project

No GoogleTest or Google Benchmark is needed to install the header-only SDK. Run from the repository root:

```sh
cmake -S packaging -B build/package-sdk
cmake --install build/package-sdk --prefix "$PWD/build/peakpulse-sdk"
cmake -S packaging/consumer -B build/package-consumer -DCMAKE_PREFIX_PATH="$PWD/build/peakpulse-sdk"
cmake --build build/package-consumer --config Release
ctest --test-dir build/package-consumer -C Release --output-on-failure --no-tests=error
```

In a consumer project, use:

```cmake
find_package(PeakPulseOrogenyCore 0.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE peak_pulse::peak_pulse)
```

The install is versioned and relocatable. In this evidence run the installed prefix had a space in its path and was moved to a different directory before the consumer configured. The top-level build and the existing MPMC API are unchanged. The separate SPSC header installs alongside the original headers.

## Reproduce the progress contract and same-rate latency runs

```sh
cmake -S tests/progress_contract -B build/progress -DCMAKE_BUILD_TYPE=Release
cmake --build build/progress --config Release
ctest --test-dir build/progress -C Release --verbose --no-tests=error
cmake -S benchmarks/matched_load -B build/matched -DCMAKE_BUILD_TYPE=Release
cmake --build build/matched --config Release
./build/matched/peak_pulse_matched_load 30000
./build/matched/peak_pulse_matched_load 300000
```

For multi-config generators, select the executable from the `Release` subdirectory. The progress test pauses move construction with semaphores, not sleeps. The same-rate benchmark uses 4 producers, 4 consumers, capacity 1,024, a deterministic offered schedule, one shared rate for both queues, and a preallocated mutex array baseline. It measures scheduled time to completed pop, including scheduler delay, rather than only successful dequeue time. Every item ID must be delivered once. It alternates implementation order over three repeats and emits raw p50/p95/p99/max and push retries. No timing threshold runs in CI.

The original throughput harness still compares against its mutex + deque baseline. Its latency rates are scaled independently to each queue’s median; identical percentage labels are not identical offered work. Its `pinned` field reports whether pinning was requested; retain stderr when judging whether pinning succeeded. Neither benchmark establishes worst-case latency, real-time guarantees, or a universal winner.

## Evidence and next steps

The Linux evidence bundle includes the repository’s full Release test results, separate sanitizer logs, raw JSON/CSV from both existing benchmark programs, and raw CSV from the fixed-rate comparison. TSan and ASan/UBSan are separate builds. The ASan/UBSan suite was rerun with leak detection disabled after LeakSanitizer could not run in the host environment; do not cite that as a leak check.

If strict successful progress under arbitrary thread suspension is a product requirement, change the design rather than renaming this implementation. Specify the precise progress and failed-try semantics first, then test a new design against adversarial schedules. Another product gate is an idle, pinned Windows/Linux benchmark run with recorded affinity and longer repetitions. The new CI workflow focuses on functional contracts and consumer packaging, not on performance claims.

## Measured snapshot: 2026-12-03

Public base `bfb9c46f787a62ae04cc4946dd71ea772d6959a8`; GCC 14.2, optimized Linux x86-64, shared AMD EPYC environment with nine available logical CPUs, no affinity pinning. Original harness: seven repetitions, 0.3 s requested measurement duration, 0.12 s warmups, capacity 1,024. These are observations, not a performance guarantee.

| Scenario | PeakPulse (M items/s) | Mutex + deque (M items/s) | PeakPulse / baseline |
| --- | ---: | ---: | ---: |
| 1P / 1C | 16.88 | 6.55 | 2.58× |
| 4P / 1C | 9.18 | 9.49 | 0.97× |
| 4P / 4C | 10.92 | 4.97 | 2.20× |

The measured 4P / 1C difference was small, and the repetition-median confidence intervals overlap. Do not call it a reliable loss or win.

Matched 4P / 4C offered rate; median of the three per-run p99 values:

| Offered items/s | PeakPulse p99 | Mutex array p99 |
| ---: | ---: | ---: |
| 30,000 | 61.1 µs | 112.3 µs |
| 300,000 | 42.6 µs | 225.3 µs |

These tail values swung across repetitions. The separate Google Benchmark measures successful queue operations (both push and pop) and uses a different baseline; do not compare its operation counters to end-to-end item throughput.

Local gates: Release 15/15; TSan 15/15; ASan/UBSan 15/15 with leak detection off; standalone progress contract 2/2 cases; relocated package consumer 1/1. Windows was not run in this session.
