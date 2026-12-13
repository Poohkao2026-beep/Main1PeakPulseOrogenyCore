# Linux x86-64 run, 13 December 2026

Raw output from one measured run of commit `e4f2b55`. Nothing here was
edited by hand; the summary tables in the top-level README are copied from
these files.

| File | What it holds |
| --- | --- |
| `perf-results.json`, `perf-results.csv` | `peak_pulse_perf`: MPMC ring buffer vs `std::mutex` + `std::deque`, throughput and open-loop latency |
| `harness-output.txt` | Console output of the same run, every repetition |
| `spsc-pair.csv` | `peak_pulse_spsc_pair`: SPSC vs MPMC queue, seven alternating pairs of 10 million items |

## Environment

- CPU: Intel Xeon @ 2.30 GHz, 4 vCPUs (KVM guest, shared cloud host), 1 NUMA node
- OS: Linux 6.18, Ubuntu 24.04 userland
- Compiler: GCC 13.3.0, `-O3 -DNDEBUG`, `release` preset (LTO on)
- Pinning: `--pin` on; frequency governor not controllable inside the VM

## Commands

```sh
cmake --preset release
cmake --build --preset release --config Release --parallel 4
ctest --test-dir build/release -C Release --output-on-failure   # 15/15 passed

./build/release/peak_pulse_perf --scenario all --producers 2 --consumers 2 \
  --capacity 1024 --items 100000 --duration-sec 2 --warmup-sec 1 \
  --repetitions 30 --pin --seed 42 \
  --json perf-results.json --csv perf-results.csv

cmake -S benchmarks/matched_load -B build/matched -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/matched
./build/matched/peak_pulse_spsc_pair > spsc-pair.csv
```

Two producers and two consumers were used instead of the README's four and
four, because eight busy threads on four vCPUs would measure the scheduler
rather than the queue.

The same commit also passed the full test suite under ThreadSanitizer
(`tsan` preset, GCC 13.3, 14/14 tests, perf smoke test excluded).

## Caveats

This is a shared virtual machine, so run-to-run spread is wide (see the
standard deviation and the 95% bootstrap interval in the CSV). Latency at
75% and 90% offered load is unstable on this host and is not summarized.
Treat these numbers as one reproducible data point, not a guarantee.
