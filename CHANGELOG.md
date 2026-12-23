# Changelog

All notable changes to this project are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/). Before 1.0.0, a minor version may
change the public API.

## [Unreleased]

No version has been tagged yet. The CMake project version is `0.1.0`, and
[releasing](docs/releasing.md) lists the steps to tag it. Everything below is
on `main` today and would ship as 0.1.0.

### Added

- `peak_pulse::MpmcRingBuffer`: a bounded multi-producer, multi-consumer queue
  in the style of Dmitry Vyukov's design. It is not lock-free: a producer
  paused between claiming and publishing a slot can delay consumers.
- `peak_pulse::SpscRingBuffer`: a bounded single-producer, single-consumer
  queue with cached indices and per-platform cache-line padding, 128 bytes on
  Apple Silicon and 64 bytes elsewhere (#8, #12, #15).
- Header-only CMake target `peak_pulse::peak_pulse` with install rules, a
  `packaging/` project that writes the CMake package config, and an
  installed-consumer example (#4, #7).
- `peak_pulse_perf`, a throughput and latency harness with a `std::mutex` and
  `std::deque` baseline, per-ID delivery checks and JSON or CSV output.
- `peak_pulse_latency`, which times each item from when it was due, so
  coordinated omission does not hide the tail (#15).

### Verification

- `tools/verify.py run --all`: Release, ASan with UBSan, and TSan builds, plus
  mutation checks that weaken each publication store and require the tests to
  fail (#11).
- GenMC model checking shows each SPSC memory order is needed, and the
  hot-path assembly is checked on x86-64 and ARM64 (#14).
- Every atomic order is mutated in CI, and each benchmark run records its
  machine and build setup (#16, #17, #18).
- CI on GCC and Clang for Linux x86-64 and ARM64, MSVC on Windows, and
  Apple Clang on macOS arm64 (#5, #12). The macOS jobs often wait for a
  runner and are cancelled, so treat macOS as not yet checked on recent
  commits.
- `tools/role_check.py` keeps changes to the queue code and changes to the
  checks in separate commits (#16, #21).

### Measured

- One Linux x86-64 benchmark run, with raw output, commands and caveats, in
  [`benchmarks/results/linux-x86_64-2026-12-13`](benchmarks/results/linux-x86_64-2026-12-13/README.md) (#10).
