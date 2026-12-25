# Claims and the evidence behind them

Every concurrency, performance and platform statement in the
[README](../README.md), with the file or check that backs it, the command that
reproduces it, and what it does not show. [Verification](verification.md)
explains each check; this page ties them to the README's sentences.

Status: **Backed** means a test, CI job or committed raw output supports the
statement as written. **Qualified** means it is supported only within the
stated limits. **Flagged** means the evidence does not support it as written;
the maintainer decides how to change it.

Written on 24 December 2026 and updated on 25 December 2026, after pull
requests #23 to #28 were merged.

## Build and platform

| README statement | Status | Evidence | Reproduce | Limits |
| --- | --- | --- | --- | --- |
| Requires CMake 3.25+ and C++20 | Backed | `cmake_minimum_required(VERSION 3.25)`, `CMAKE_CXX_STANDARD 20` with `CMAKE_CXX_STANDARD_REQUIRED ON` and `CMAKE_CXX_EXTENSIONS OFF` in `CMakeLists.txt`; `cxx_std_20` on the `peak_pulse` interface target | `cmake --preset dev` | |
| Compilers: GCC 12+, Clang 15+, MSVC 19.34+ | Qualified | CI builds with the compilers on `ubuntu-latest` and `ubuntu-24.04-arm` (GCC 13 and Clang 18 at the time of writing), `windows-latest` MSVC, and Apple Clang on `macos-latest`. On 24 December 2026 the `release` check also passed locally with GCC 12.4 and Clang 15.0.7 | `python3 tools/verify.py run release --cxx g++-12` | No CI job builds with GCC 12, Clang 15 or MSVC 19.34, so the minimums are checked once by hand, not on every change. |
| Fetches GoogleTest 1.15.2 and Google Benchmark 1.8.3 | Backed | `GIT_TAG v1.15.2` and `GIT_TAG v1.8.3` in `cmake/Dependencies.cmake` | | Tags, not commit hashes. |
| TSan is not available with MSVC | Backed | `cmake/Sanitizers.cmake` stops with an error if TSan or UBSan is requested with MSVC | | |
| Consume the library outside the source tree | Qualified | The `contract-and-sdk` CI job installs through `packaging/`, moves the install, and builds `packaging/consumer` against it with `find_package` on Ubuntu and Windows | see `.github/workflows/product-contract.yml` | The root `CMakeLists.txt` exports targets but writes no package config, so `find_package` works only after installing through `packaging/`. `examples/installed-consumer`, which the README links, includes the targets file directly and is not built in CI. |

## Tests and verification

| README statement | Status | Evidence | Reproduce | Limits |
| --- | --- | --- | --- | --- |
| The suite covers FIFO order, full and empty states, wraparound and element lifetime | Backed | `RingBufferTests.PreservesFifoOrder`, `ReportsFullAndRecoversAfterDrain`, `WrapsAroundRepeatedlyWithoutLossOrDuplication`, `DestroysEachMoveOnlyValueExactlyOnce`, `DestructorDrainsRemainingValues` in `tests/ring_buffer_tests.cpp` | `ctest --preset dev -C Debug` | These test the MPMC queue. The SPSC queue is tested by `tests/progress_contract/spsc.cpp`, outside the root CMake build. |
| A 10-million-item MPMC stress test | Backed | `RingBufferStressTests.DeliversTenMillionItemsExactlyOnceWithFourByFourMpmc` | same | 4 producers and 4 consumers on whatever cores the machine has. |
| `verify.py run --all` builds and tests Release, ASan with UBSan, and TSan, and runs a mutation check for each queue | Backed | `python3 tools/verify.py list` names six checks: `release`, `asan-ubsan`, `tsan`, `mutation`, `spsc-tsan`, `spsc-mutation`; each runs in the `Verify` workflow | `python3 tools/verify.py run --all` | TSan is dynamic: it sees only the interleavings the tests produce. A mutation check shows one weakened order is caught, not that every order is needed. |
| Sanitizer and mutation checks run on every pull request, with GCC and Clang (roadmap) | Backed | `.github/workflows/verify.yml`, matrix over `g++` and `clang++` on x86-64 and ARM64 Linux | | |
| SPSC memory orders shown necessary by GenMC at small bounds (roadmap) | Backed | `benchmarks/results/genmc-2026-12-15/`: the SPSC harness passes under RC11, IMM, TSO and ARMv8, and each of four weakened orders is caught | `python3 tools/model_check.py --genmc /path/to/genmc` | Bounded: capacities 1 to 3 with up to 5 items, not every size. The `Memory model` workflow runs only when `include/`, the harness or the tool changes. |
| Hot-path assembly checked on x86-64 and ARM64 (roadmap) | Backed | `tools/codegen_check.py` in the `Memory model` workflow, with a self-test that plants four bad patterns | `python3 tools/codegen_check.py --self-test` | Runs only on the same path filter as GenMC. |
| No GenMC proof for the MPMC queue (roadmap, unticked) | Backed | `benchmarks/results/genmc-2026-12-15/README.md` says the MPMC queue is not covered | | |
| Built largely with AI tools; the queue code is now reserved for the maintainer | Backed | `git log -- include/` shows commits written with GitHub Copilot and with Claude, for example `17c7bb7` and `3d8d402`; `tools/role_check.py` enforces the reservation from 15 December 2026 | `git log --format='%h %an %s' -- include/` | The reservation is checked from commit trailers, which a commit can leave out. |

## Queue behaviour

| README statement | Status | Evidence | Reproduce | Limits |
| --- | --- | --- | --- | --- |
| Capacity must be a power of two and at least two | Backed | `static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, ...)` in `ring_buffer.hpp`; `tests/compile_fail_capacity_one.cpp`, checked at configure time | `cmake --preset dev` prints "Verified: capacity-one queue fails its compile-time assertion" | MPMC queue only. The SPSC queue takes any capacity above zero. |
| `try_push` and `try_pop` report full and empty without waiting | Backed | `ReportsFullAndRecoversAfterDrain`; `docs/product-verification.md` | | A failed try means "not available now", not "globally full or empty"; see `GLOSSARY.md`. |
| The queue does not allocate on push or pop | Backed | `tests/adversarial/alloc_guard.cpp` arms a global allocation guard around pushes and pops on both queues; its self-test build must abort | `cmake -S tests/adversarial -B build/adversarial && cmake --build build/adversarial && ctest --test-dir build/adversarial` | Storage only: a value type's own constructors or destructor may allocate. |
| The MPMC queue is not strictly lock-free | Backed | `docs/product-verification.md`, `tests/progress_contract/progress.cpp` | `python3 tools/verify.py run spsc-tsan` | The SPSC queue is lock-free in the sense its header checks: `std::atomic<std::size_t>::is_always_lock_free` must hold, and each call takes a bounded number of steps. |
| No real-time deadlines are claimed | Backed | | | |

## Performance

All numbers come from shared cloud VMs. None is a general performance claim.

| README statement | Status | Evidence | Reproduce | Limits |
| --- | --- | --- | --- | --- |
| MPMC vs mutex throughput table | Qualified | `benchmarks/results/linux-x86_64-2026-12-13/` (raw JSON, CSV, console output, commands) | the `peak_pulse_perf` command in the README | One 4-vCPU KVM guest; no runs with more threads than vCPUs. |
| p99 latency table | Qualified | `benchmarks/results/linux-x86_64-2026-12-13/` | | Measured from send time, so coordinated omission understates both tails. The README says so above the table and no longer draws a ratio from it. The table stays until a due-time rerun replaces it. |
| SPSC moves about 9× more items than MPMC | Qualified | `spsc-pair.csv` in the same folder: 7 alternating pairs | `peak_pulse_spsc_pair` from `benchmarks/matched_load` | Unpinned, yielding on full and empty, one VM. |
| The same commit passed the full suite under TSan | Backed | `benchmarks/results/linux-x86_64-2026-12-13/README.md`: `tsan` preset, GCC 13.3, 14 of 14 tests, perf smoke test excluded | `ctest --preset tsan` | |
| Checked-in figures are from a short unpinned Windows run | Backed | stated beside the figures | | Demonstrates the plotting pipeline only. |

`benchmarks/compare` compares the SPSC queue with `rigtorp::SPSCQueue` and
`moodycamel::ReaderWriterQueue`. On one shared VM, PeakPulse's SPSC queue had
lower throughput than both with GCC
([results](../benchmarks/results/compare-linux-x86_64-2026-12-23/README.md)).
The README makes no speed claim against other queues.

## Linux x86-64, Linux ARM64 and Apple Silicon

- **Linux x86-64 and ARM64** run every `verify.py` check on each pull request.
- **macOS arm64** has its own workflow (`release`, `tsan`, `mutation`, and an
  SPSC benchmark). Since 15 December 2026, GitHub has usually not given these
  jobs a runner ("not acquired ... due to capacity constraints"), so they end
  as cancelled and the workflow shows as failed, on `main` as well as on pull
  requests. The `release` job did get a runner and pass on 23 December 2026, on
  the branch of pull request #25. Treat TSan and mutation on macOS as
  not run since 15 December.
- **Cache-line padding differs by platform.** The SPSC queue pads to 128 bytes
  on Apple Silicon and 64 bytes elsewhere, so a layout result on one does not
  carry over to the other.
- **No CPU pinning on macOS.** Benchmarks there run unpinned; see
  `docs/tamper-resistance.md`.
- **GenMC runs on Linux x86-64 only.** Its ARMv8 model is a model of the
  architecture, not a run on Apple hardware.

## TSan and memory-model caveats

- ThreadSanitizer reports races only in executions it observes. A clean run
  is evidence, not proof.
- **Clang's TSan can skip memory it thinks is private.** Until 25 December
  2026 the threaded SPSC test kept its queue on the stack. After inlining,
  Clang 18's TSan treated it as a local that does not escape and left the
  slot reads uninstrumented, so the SPSC mutant was never caught under Clang
  on a 4-vCPU VM, while GCC 13 caught it every time. The test now puts the
  queue on the heap, and both compilers catch the mutant in 10 of 10 runs.
  A new test that keeps shared state in a local can hit the same gap.
- Until 24 December 2026, `tools/verify.py` reused each check's build folder.
  Running it with a different `--cxx` than the last run made CMake delete the
  cache and drop the sanitizer flags for that run, so sanitizer checks passed
  on uninstrumented builds and mutants falsely survived. CI was not affected,
  because each job starts from a fresh clone with one compiler. The check now
  configures with `cmake --fresh`.
- GCC warns that TSan does not support `std::atomic_thread_fence`. The queue
  headers use no standalone fences today; code that adds one needs another
  way to check it.
- GenMC checks the SPSC queue at small bounds under four memory models. The
  MPMC queue has no model check; its orders are covered by TSan stress tests
  and by `tools/mutate_atomics.py`, which weakens each strong order and
  requires a test to fail.

## Headers

No comment in `include/peak_pulse/` claims lock-freedom, wait-freedom,
real-time behaviour or production readiness. The only mention is the SPSC
header's `static_assert` that index atomics are always lock-free, which is a
build check, not a claim about the queue. The headers are the maintainer's to
change, so this page records them and does not edit them.
