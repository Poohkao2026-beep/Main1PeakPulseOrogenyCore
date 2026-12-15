# Tamper resistance

The easiest way to make a check pass is to change the check. That is true of a tired person and of an AI agent paid in green ticks. This page lists what stops it in this repository, what an outside design proposed, and what was kept from it.

## What stops a faked result

1. **Only GitHub's CI counts.** Every check runs from a fresh clone on GitHub's machines. A number produced on someone's laptop, or a JSON file edited by hand, never reaches a pull request's checks.
2. **Every check shows it can fail.** A check that cannot fail proves nothing, so each has a planted bug it must catch:

   | Check | Planted bug it must catch |
   | --- | --- |
   | `mutation`, `spsc-mutation` | A weakened memory order in the queue |
   | `tools/model_check.py` | Four weakened orders; a run that explores no execution is reported as `vacuous` and fails |
   | `tools/codegen_check.py --self-test` | A `seq_cst` publish, a relaxed publish, a function call inside push and a spin without ARM's `yield` |
   | `peak_pulse_alloc_guard_self_test` | An allocation while the guard is armed |

3. **The gate's thresholds live in code.** `tools/latency_gate.py` fixes alpha at 0.05, needs at least 5 interleaved runs a side (15 by default), and has no option to loosen either. It runs both sides on the same machine in alternation, so it never compares against a stored number.
4. **The gate refuses numbers from the wrong build.** Each `peak_pulse_latency` result records whether it was optimised, built with `NDEBUG`, and built with any sanitizer. The gate refuses a run that fails any of the three.
5. **Nothing is preloaded.** `tools/verify.py` refuses to run while `LD_PRELOAD`, `LD_AUDIT` or `DYLD_INSERT_LIBRARIES` is set, because a preloaded library could replace `malloc`, the clock or the thread functions under every test. Sanitizer options are set in full by the script, so values from the caller's environment never reach a sanitizer.
6. **Each commit keeps to its role.** In CI, `tools/role_check.py` fails a pull request when:
   - a `Builder:` commit changes `tests/`, `tools/`, `benchmarks/latency/` or a workflow;
   - a `Verifier:` commit changes `include/`;
   - any commit written with Claude changes `include/peak_pulse/`, which is reserved for the owner's own queue code.

   It also lists every verification file the pull request changes, whoever changed it. Commit subjects can be mislabelled, so treat the check as a tripwire. The list of changed verification files is what a reviewer should read.

### One step only the owner can take

GitHub enforces none of this until `main` requires it. Under **Settings > Branches**, a branch protection rule for `main` can require the `roles`, `verifier-self-test` and check jobs to pass before merging. Only the repository's owner can change that setting.

## The outside design, checked

On 2026-12-15 Poohkao shared another AI's "zero-trust" harness. It had four parts: `vm_tune.sh`, `tests/duet_sentinel.hpp`, `scripts/hermetic_judge.sh` and a `CLAUDE.md`. Its aim was right; much of the code would not have worked as written.

| Idea | Verdict | What happened |
| --- | --- | --- |
| Refuse to report numbers from a non-`NDEBUG` build (`DUET_REQUIRE_RELEASE`) | Kept, moved | The design's version is a compile-time `#error`. Here the gate refuses the run instead, which also covers optimisation level and sanitizers (point 4 above). |
| Strip `LD_PRELOAD` and sanitizer options (`unset`, `env -i`) | Kept | `verify.py` refuses to run with a preload set (point 5). |
| Scan the binary for mutex symbols with `nm` | Replaced | A symbol scan sees the whole program, so a lock used anywhere, such as by the test's own threads or the standard library, looks the same as one in the queue. It also misses any call that isn't a mutex. The assembly check now fails on any call out of push, pop or the spin. |
| Serialized timestamps (`lfence; rdtscp; lfence`) | Kept | `peak_pulse_latency` now fences `rdtsc` on both sides, as its ARM64 read already did with `isb`. A read costs 21 ns here instead of 11.5 ns. Both sides of a gate pay this, but absolute numbers taken before the change used the cheaper read. |
| Builder may not edit tests; Verifier audits | Kept, enforced | The design states it as a rule; `role_check.py` checks it in CI (point 6). |
| `HARNESS.sha256` manifest of the test files | Dropped | The manifest lives in the same repository the Builder edits, so the commit that changes a test can update the manifest too. Git history and the role check already show every change. |
| `chattr +i` on the tests | Dropped | The flag lives on one machine's disk and does not travel through Git, so a fresh clone or CI never sees it. It needs root, and it would also block the owner's own edits. |
| Compile-time salt in test tokens | Dropped | The default salt is printed in the header, and CI builds from source anyway. The stress tests already check every item by producer and sequence number. |
| Global `operator new` defined in a header | Dropped | Two files including the header would each define it, which breaks C++'s one-definition rule. `tests/adversarial/alloc_guard.cpp` and the latency tool each define it once, in a `.cpp` file. |
| Pass if the 5-run median p99.9 beats `baseline_locked.json` | Dropped | A stored number from one machine means nothing on another, and comparing a median to a fixed value ignores noise. The gate re-measures both sides together and tests the difference. |
| Fail if any producer gets under 15% of the items | Dropped | The MPMC queue promises no fairness between producers, and the 15% threshold has no basis. The stress test checks what the queue does promise: every item arrives exactly once and in per-producer order. |
| `alignas(128)` everywhere | Dropped | 128 bytes is right on Apple Silicon and wasteful on x86-64, where lines are 64 bytes. `spsc_cache_line_size` already chooses per platform. The queue code is the owner's to change. |
| `scripts/hermetic_judge.sh` as a whole | Dropped | The first version's `judge.py` read `sys.argv` without an index, so it crashed on every run; the later version fixes that. Both build `duet_verify_bench` and `set_pulse_journal`, which do not exist, and need `perf` access the CI runners do not give. Its useful steps already run in CI: sanitizers, the oversubscribed stress test, and journal chaos in SET-PULSE PR 5. Its comparison against a stored baseline is weaker than `tools/latency_gate.py`, which runs both sides on the same machine in alternation. |
| Happens-before proof templates | Left to the owner | They annotate the queue source, which Poohkao writes. [memory-model.md](memory-model.md) already explains every order, and GenMC plus `tools/mutate_atomics.py` show each one is needed. |
| 128-byte producer and consumer control blocks | Left to the owner | A layout change inside the queue. It may help on Apple Silicon, where lines are 128 bytes, and should be measured there with `tools/latency_gate.py` before and after. |
| Mutating `alignas` | Dropped | Layout is not correctness: no test can fail when an alignment shrinks, so every such mutant would survive and the gate would mean nothing. Its effect belongs in a measured A/B run. |
| Mutating every atomic order | Kept | `tools/mutate_atomics.py`, run in CI as `atomic-mutants`. It found the untested copying push. |
| ARM64 CI, GenMC log, setup in every report | Kept | `check-arm64`, [genmc-2026-12-15](../benchmarks/results/genmc-2026-12-15/), and the `machine` block with `tools/bench_report.py`. |
| `vm_tune.sh` run as root | Moved to the steps below | These are one-off steps on a dedicated Linux box, not something a repository should run. The script also had a bug: `no_turbo=0` turns turbo on, which makes clock speed vary between runs. |

## The role check, run on PR 14 and 15

The role check did not exist when PRs 14 and 15 were written. Run over those commits, it flags four of my `Builder:` commits that also changed checks. History was not rewritten, so the flags stay visible:

- **`17c7bb7` (SPSC cached indices).** It changed the GenMC harness, the four mutant patterns and the macOS benchmark variant. The mutants now weaken the new cached loads, which are the same orders in new places, and all four are still caught. The harness change made it attempt each call once, and its reason is in [memory-model.md](memory-model.md).
- **`3d8d402` (ARM yield hint).** It widened the x86 pause pattern to accept GCC's spelling, `rep nop`, which is the same bytes as `pause`. It also added a rule and a mutant for ARM's `yield`, so the check got stricter.
- **`04c29b5` (due-time latency).** It shortened the perf smoke test's latency phase with `--latency-sec 0.05`, so the smoke test stays fast.
- **`f71b136` (MSVC build fix).** It replaced `sscanf` in the latency tool. This was a build fix to the measuring tool and should have been labelled `Verifier:`.

None of the four loosened a check, but by the workflow's own rule each belonged in a separate `Verifier:` commit. The flags on `include/peak_pulse/` in those commits come from a reservation made after they were written.

## Benchmarking on your own machine

### MacBook Pro (Apple Silicon, macOS)

- **No pinning.** macOS has no call that pins a thread to a core on Apple Silicon. Run the latency tool without `--cpus`; the JSON records `producer_pinned: false`. Quality-of-service classes steer threads toward performance cores, but only as a hint.
- **No `perf`.** Use Instruments' CPU Counters template (`xctrace`) for cycles, instructions and cache misses. `perf c2c` has no macOS equivalent.
- **Check the timer resolution.** Read `timer.ns_per_tick` in the JSON. Earlier Apple chips count at 24 MHz, about 42 ns a tick, which blurs percentiles under 100 ns.
- **Keep conditions fixed.** Stay on the power adapter with Low Power Mode off, close other apps, and run A and B interleaved with `tools/latency_gate.py` as on Linux.

### A dedicated Linux machine

Run these by hand, as root, on a machine used for nothing else. Each is reversible with a reboot.

```bash
cpupower frequency-set -g performance                        # fixed governor
echo 1 > /sys/devices/system/cpu/intel_pstate/no_turbo       # 1 turns turbo off: steadier clocks
echo never > /sys/kernel/mm/transparent_hugepage/enabled     # no compaction stalls
swapoff -a
sysctl -w kernel.perf_event_paranoid=-1                      # perf for any user; dedicated box only
```

For the measurement cores, add `isolcpus=2,3 nohz_full=2,3 rcu_nocbs=2,3` to the kernel command line and reboot, then run with `--cpus 2,3 --mlock`. Check `producer_cpu_siblings` in the JSON so that the producer and consumer do not share a physical core. Huge pages only help code that asks for them, and this repository's code doesn't.
