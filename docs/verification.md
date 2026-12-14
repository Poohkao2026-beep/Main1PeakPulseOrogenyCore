# Verification

One command answers "does PeakPulse still work, and would the tests notice if it didn't?"

```sh
python3 tools/verify.py doctor          # can this machine run the checks?
python3 tools/verify.py run --all       # release, asan-ubsan, tsan, mutation
python3 tools/verify.py run tsan --json # one check, machine-readable
```

It needs Python 3.9+, CMake 3.25+, a C++20 compiler and nothing else. CI runs the same script, one check per job, so a local `VERIFIED` and a green CI run mean the same thing.

## What each check proves

| Check | Proves | Does not prove |
| --- | --- | --- |
| `release` | Release build with warnings as errors; every unit and stress test; capacity one fails to compile; the perf harness emits valid JSON | Absence of races or memory errors; any timing claim |
| `asan-ubsan` | No out-of-bounds access, use-after-free, leak or undefined behaviour on any path the tests reach | Paths the tests never run |
| `tsan` | No data race in the interleavings the 4×4 MPMC and SPSC stress tests produce | Every interleaving. TSan observes executions; it is not a model checker |
| `mutation` | The tests catch a real ordering bug (below) | That every other memory order is load-bearing |

`python3 tools/verify.py list` prints the same table from the code, so it cannot drift from what runs.

## Why the mutation check exists

A green TSan run says no race was seen. It does not say the tests could see one. The `mutation` check builds the queue with slot publication weakened from `memory_order_release` to `memory_order_relaxed` (`PEAK_PULSE_MUTATE_WEAKEN_ORDER`) and requires the suite to fail.

On x86-64 that mutant passes an ordinary Release build, because the hardware is strongly ordered. It only fails under TSan, which models the C++ memory model rather than the CPU. So the check counts the mutant as **killed** only when all three hold:

1. the mutant compiled (a broken build is never a kill),
2. ctest failed with `ThreadSanitizer: data race` in the log, and
3. `RingBufferTests.PublishesSlotDataWithReleaseOrdering`, the test written for this property, is among the failures.

If a refactor weakens that test, the check fails with "Mutant survived" and the pull request goes red.

## The report

Every run writes `build/verify/report.json`:

```json
{
  "schema_version": 1,
  "commit": "…",
  "dirty": false,
  "doctor": { "ok": true, "tools": { "cmake": "…", "cxx": "…" } },
  "checks": [
    { "name": "mutation", "expect": "killed", "status": "passed",
      "reason": "Mutant killed by a ThreadSanitizer data race.",
      "exit_codes": [0, 0, 8], "seconds": 12.9,
      "log": "build/verify/mutation.log", "log_sha256": "…" }
  ],
  "skipped": [],
  "ok": true
}
```

The log hash ties the verdict to the exact output it was read from. CI uploads the report and logs as an artifact on every run.

## Troubleshooting

- **`vm.mmap_rnd_bits is 32`**: older TSan runtimes crash on newer kernels. Run `sudo sysctl vm.mmap_rnd_bits=28`. `doctor` checks this for you.
- **Configure fails fetching GoogleTest**: the first configure needs network access, or installed GTest and Google Benchmark packages.
- **macOS**: Apple's ThreadSanitizer runtime ignores accesses made inside its interceptors by default, and Clang routes payload copies through `__tsan_memcpy`, one of them. The planted race then goes unreported, so `verify.py` adds `ignore_interceptors_accesses=0` to `TSAN_OPTIONS` on macOS.
- **MSVC**: `tsan` and `mutation` need a Clang or GCC toolchain. Windows coverage is the separate MSVC workflow.

The [macOS arm64 workflow](../.github/workflows/macos-arm64.yml) runs `release`, `tsan` and `mutation` with Apple clang on Apple Silicon, which is weakly ordered, unlike x86-64. It also runs the SPSC contract test in Release and under TSan, and the SPSC vs MPMC benchmark, uploading the raw CSV. `asan-ubsan` is left out there because LeakSanitizer does not run on macOS arm64.

The packaging and progress-contract checks live in [product verification](product-verification.md) and run in their own workflow.
