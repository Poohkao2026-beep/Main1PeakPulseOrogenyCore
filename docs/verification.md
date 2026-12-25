# Verification

One command answers "does PeakPulse still work, and would the tests notice if it didn't?"

[Claims and evidence](claims.md) ties each statement in the README to the check, file or command behind it.

```sh
python3 tools/verify.py doctor          # can this machine run the checks?
python3 tools/verify.py run --all       # all six checks below
python3 tools/verify.py run tsan --json # one check, machine-readable
```

It needs Python 3.9+, CMake 3.25+, a C++20 compiler and nothing else. CI runs the same script, one check per job, so a local `VERIFIED` and a green CI run mean the same thing.

## What each check proves

| Check | Proves | Does not prove |
| --- | --- | --- |
| `release` | Release build with warnings as errors; every unit and stress test; capacity one fails to compile; the perf harness emits valid JSON | Absence of races or memory errors; any timing claim |
| `asan-ubsan` | No out-of-bounds access, use-after-free, leak or undefined behaviour on any path the tests reach | Paths the tests never run |
| `tsan` | No data race in the interleavings the MPMC unit and 4×4 stress tests produce | Every interleaving. TSan observes executions; it is not a model checker |
| `mutation` | The tests catch a real ordering bug in the MPMC queue (below) | That every other memory order is load-bearing |
| `spsc-tsan` | No data race in the SPSC contract tests (wrap-around, paused peers, 2.05 million threaded hand-offs) or the MPMC progress contract | Every interleaving |
| `spsc-mutation` | The SPSC tests catch the producer publishing its write index without `release` | That the consumer's `release` of its read index is load-bearing under these tests |
| `atomic-mutants` (CI job) | Every strong order in both queues is load-bearing under the TSan suites: weakening any one of the 9 makes a test fail ([below](#every-atomic-not-just-one)) | That the orders are correct, only that no test-invisible one exists; GenMC covers correctness for SPSC |
| `check-arm64` (CI job) | The release, TSan and mutation checks pass on Linux ARM64 hardware, a weakly ordered CPU, as well as on macOS arm64 | Timing on ARM64 |

The last column's gaps are closed elsewhere: [memory-model.md](memory-model.md) uses the GenMC model checker to prove that each of the SPSC queue's four acquire and release orders is needed, and reads the assembly to show they compile to no fences on x86-64 and one acquire load and one release store per call on ARM64.

Two more checks run in CI outside `verify.py`, from [`tests/adversarial`](../tests/adversarial): an **allocation guard**, a global `operator new` that stops the process if either queue allocates on push or pop once started (with a self-test build that allocates on purpose and must be stopped), and an **oversubscribed stress test** with twice as many threads as CPUs, which checks that every MPMC item arrives exactly once and in per-producer order, and that a watchdog never sees progress stop. The 10^8-item run is in the [VM audit report](../benchmarks/vm_audit_report.md).

`python3 tools/verify.py list` prints the same table from the code, so it cannot drift from what runs.

What stops someone, or an agent, from changing a check to get a pass is in [tamper-resistance.md](tamper-resistance.md): the role check, the build check on benchmark numbers, the refusal to run with a preloaded library, and one setting only the repository's owner can turn on.

## Why the mutation check exists

A green TSan run says no race was seen. It does not say the tests could see one. The `mutation` check builds the queue with slot publication weakened from `memory_order_release` to `memory_order_relaxed` (`PEAK_PULSE_MUTATE_WEAKEN_ORDER`) and requires the suite to fail.

On x86-64 that mutant passes an ordinary Release build, because the hardware is strongly ordered. It only fails under TSan, which models the C++ memory model rather than the CPU. So the check counts the mutant as **killed** only when all three hold:

1. the mutant compiled (a broken build is never a kill),
2. ctest failed with `ThreadSanitizer: data race` in the log, and
3. `RingBufferTests.PublishesSlotDataWithReleaseOrdering`, the test written for this property, is among the failures.

If a refactor weakens that test, the check fails with "Mutant survived" and the pull request goes red. ctest prints every test's name whether it passed or not, so condition 3 looks for the name in ctest's list of failed tests, not anywhere in the log. That list also catches Apple's TSan runtime, which aborts the test instead of exiting with an error.

`spsc-mutation` applies the same three conditions to the SPSC queue, which lives in its own CMake project under `tests/progress_contract`. It weakens the producer's publication of `write_` (`PEAK_PULSE_SPSC_MUTATE_WEAKEN_ORDER`), and `peak_pulse_spsc_contract` must be among the failures. Until this check existed, the main suite never exercised `SpscRingBuffer`, so nothing proved its TSan run could see a race.

**Compiler blind spot.** With Clang 18 (the ARM64 runner's default) and Clang 20, the `spsc-mutation` mutant survives at `-O1`: ThreadSanitizer does not report the planted race once the queue is inlined. It does report it at `-O0`, with `-fno-inline`, with GCC 13, and with Clang 21 (the x86 runner's), so the test can see the bug and the gap is in what those Clang versions' TSan observes after inlining, not yet understood. The ARM64 job therefore runs `spsc-mutation` with GCC. The SPSC orders do not rest on TSan alone: GenMC proves each of them is needed ([memory-model.md](memory-model.md)).

## Every atomic, not just one

The two mutation checks above each weaken one chosen order. `tools/mutate_atomics.py` weakens all of them, one at a time: each `acquire`, `release`, `acq_rel` and `seq_cst` in `ring_buffer.hpp` and `spsc_ring_buffer.hpp` (9 sites today) becomes `relaxed` on a copy of the tree, and the TSan builds of both test suites must fail. It skips comments and the existing mutation branches, and it stops with an error if a site no longer matches, rather than testing nothing.

```sh
python3 tools/mutate_atomics.py --list     # the sites it will weaken
python3 tools/mutate_atomics.py --jobs 4   # several minutes: one TSan build per site
```

Its first run found a real gap. Weakening the `acquire` in the **copying** `try_push` (`ring_buffer.hpp:144`) passed every test, because every threaded test pushed by move, so nothing exercised that overload under contention. `RingBufferStressTests.CopyingPushDeliversExactlyOnceWithFourByFourMpmc` now does, and the mutant is killed. All 9 are killed; the `atomic-mutants` job in CI keeps it that way and uploads `build/mutate/report.json`.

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

The [macOS arm64 workflow](../.github/workflows/macos-arm64.yml) runs `release`, `tsan`, `mutation`, `spsc-tsan` and `spsc-mutation` with Apple clang on Apple Silicon, which is weakly ordered, unlike x86-64. It also runs the SPSC contract test in Release and the SPSC vs MPMC benchmark for three SPSC layouts, uploading the raw CSV. `asan-ubsan` is left out there because LeakSanitizer does not run on macOS arm64.

The packaging and progress-contract checks live in [product verification](product-verification.md) and run in their own workflow.
