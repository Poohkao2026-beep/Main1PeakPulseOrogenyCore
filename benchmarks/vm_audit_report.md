# VM audit report, 14 December 2026

The result of one Builder and Verifier round, measured on the same machine as the [baseline](duet_baseline.md): a Firecracker VM with 4 vCPUs (Intel Xeon @ 2.10 GHz, one thread per core, one NUMA node), Linux 6.18, GCC 13.3. Raw files are in [`results/duet-2026-12-14/`](results/duet-2026-12-14/).

**In short:** the SPSC queue moves 42% more items per second, with p < 0.001. Its p99.9 did not change measurably, and on this VM it cannot: the hypervisor takes each vCPU away for up to 3 ms about 3,300 times a second, and that sets every percentile above p99. No measured metric regressed. The old harness was found to hide its tail and now measures it.

## Before and after

SPSC queue, previous header (before) against the shipped one (after), each side pinned to its own vCPU, spinning with `pause`, `mlockall`, TSC timestamps, 15 interleaved runs per side. Latency is **response**, from when each item was due at 1 million items per second, so a stalled producer cannot hide its backlog. Medians of the per-run values; p from a two-sided Mann-Whitney test; differences count only at p < 0.05.

| Metric | Before | After | 95% interval of the change | p | Verdict |
| --- | ---: | ---: | ---: | ---: | --- |
| Throughput, no timer reads | 46.8 M/s | 66.5 M/s | +12.0 to +32.9 M/s | < 0.001 | improved |
| p50 | 397 ns | 381 ns | −38 to +76 ns | 0.92 | no significant difference |
| p99 | 173 µs | 244 µs | −1.32 ms to +263 µs | 0.60 | no significant difference |
| p99.9 | 4.52 ms | 2.06 ms | −7.39 ms to +541 µs | 0.30 | no significant difference |
| p99.99 | 6.75 ms | 3.00 ms | −9.67 ms to +33 µs | 0.13 | no significant difference |
| IPC | not supported | not supported | | | this VM exposes no hardware counters |
| L1 and LLC misses | not supported | not supported | | | same |
| Heap allocations after start | 0 | 0 | | | every run had the guard set to abort |
| ThreadSanitizer | clean | clean | | | `verify --all`, stress test, allocation guard |
| Journal chaos (SET-PULSE) | 4 faults in 350 damaged journals | 0 faults | | | [set-pulse-practice PR 5](https://github.com/Poohkao2026-beep/set-pulse-practice/pull/5): 50 runs of truncation, torn writes, and bit flips in a record, its CRC, its size field and the header, plus 50 SIGKILLs mid-ingest; each file replayed twice with identical output; golden digest unchanged |

The same comparison in the repository's own `spsc_pair` benchmark (unpinned, `yield`), 35 samples per side: 69.4 to 97.2 M items/s (p < 0.001). The MPMC queue, which did not change, measured 10.5 and 10.1 M items/s in those runs (p = 0.73), so the machine did not drift between sides.

**What the protocol asked for and what this shows.** The protocol asks to prove statistically that p99.9 improved. It did not: the median fell from 4.52 to 2.06 ms, but p = 0.30, and the interval includes no change. Calling that an improvement would be reading noise. On dedicated hardware, with the VM stalls gone, the same gate is the one to run; see the last section.

## The adversarial suite, rerun

| Check | Result |
| --- | --- |
| `python3 tools/verify.py run --all` | VERIFIED, 6 of 6 (Release, ASan and UBSan, TSan, mutation, SPSC TSan, SPSC mutation) |
| GenMC, `tools/model_check.py` | PROVED, 20 of 20: the new header verifies under RC11, IMM, TSO and ARMv8 at three bounds, and each of the four mutants is caught under RC11 and IMM |
| Assembly, `tools/codegen_check.py --self-test` | MINIMAL with Clang and GCC for x86-64 and ARM64; all three self-test mutants caught |
| Oversubscribed stress, `-O3 -march=native` | 8 threads on 4 vCPUs. MPMC: 10^8 items, 4 producers and 4 consumers, every item exactly once, every consumer saw each producer's items in order, 55 s. SPSC beside 6 busy threads: 10^8 items in order, 190 s. No stall over the 30 s watchdog |
| Oversubscribed stress, ThreadSanitizer | 10^6 items each way, no reports |
| Allocation guard | 2 × 10^6 SPSC and 2 × 10^6 MPMC items with a global `operator new` that stops the process on any allocation after start: none. The self-test build allocates once and is stopped, so the guard is live |

**Disassembly diff**, `-O3 -march=native` ([diff](results/duet-2026-12-14/gate/disassembly/spsc-base-vs-cached.diff)): before, `try_push` loaded `read_` from the consumer's line on every call. After, the fast path compares against `read_cache_` on the producer's own line, and the load of `read_` moves to a cold branch taken only when the queue looks full. `try_pop` mirrors it. No fence or locked instruction appears in either version.

**`perf`.** `perf stat -d -d` ran on the `-O3 -march=native -DNDEBUG` build ([before](results/duet-2026-12-14/baseline/perf-stat-spsc-1M.txt), [after](results/duet-2026-12-14/gate/perf-stat-spsc-1M-cached.txt)). Software counters work: 34 context switches and 2 migrations in 10 s of task time. Every hardware event, cycles, instructions, L1 and LLC included, reads `<not supported>`. `perf c2c` stops with "memory events not supported" ([output](results/duet-2026-12-14/baseline/perf-c2c.txt)). So IPC, cache misses and false-sharing hit counts were not measured here.

## What else the round found and fixed

1. **The old harness hid its tail** (coordinated omission). `peak_pulse_perf` stamped each item when it was sent and measured each load for about 10 ms. It now stamps the due time and runs each load for a second. Ring buffer, 2 producers and 1 consumer, half load, 5 runs each: p99.9 rose from 43 µs to 2.46 ms and the maximum from 47 µs to 3.44 ms (p = 0.012). The mutex baseline could not keep up at half load at all; its p50 grew to 189 ms, which the old stamp reported as 42 µs. The README's latency table is marked as measured the old way. [Methodology](../docs/benchmarking.md).
2. **A GenMC run that checked nothing counted as a proof.** If every execution is blocked, GenMC still says "No errors". `model_check.py` now reports such a run as vacuous and fails. This was caught when a first harness change made all four mutants pass.
3. **`SpinBackoff` did nothing on ARM.** It compiled to a compiler-only fence. It now issues `yield`, ARM's spin-wait hint, and the assembly check proves `pause` on x86-64 and `yield` on ARM64. Not measurable on this x86 VM.
4. **The gate printed a 10.8 ms latency as "10.8 M/s"** in its progress lines. Fixed; the saved summaries were not affected.

## Points from the pasted review

| Point | Verdict |
| --- | --- |
| The 17.9 µs p99 is in microseconds, and may be scheduling jitter rather than the queue | Partly right, and the real problem was the opposite. The number was too low, not too high: the harness stamped send time and measured for about 10 ms, so it missed the VM's millisecond stalls. The queue's own hand-off is about 380 ns at p50, measured now in nanoseconds with the TSC |
| Uses `std::this_thread::yield()` instead of `_mm_pause()` | Partly right. The library's `SpinBackoff` already used `pause` on x86-64, but on ARM it did nothing, and the benchmarks and tests waited with `yield`. ARM now gets `yield` (the instruction), the new latency tool and pinned harness producers spin with `pause`, and the code that is meant to share cores, such as the stress test, still yields on purpose |
| Pin cores and measure in nanoseconds | Right, and done: pinned tiers, `mlockall`, TSC timestamps (14 ns per read, against 25 to 29 ns for `steady_clock`), reported in nanoseconds |
| 128-byte padding as a strength | Right only for Apple Silicon, whose cores report 128-byte lines. On this x86 VM a 128-byte layout was not clearly faster, so x86 stays at 64 |
| Honest "not strictly lock-free" wording | Right, and kept: a producer paused between claiming and publishing an MPMC slot blocks consumers that reach it. The 10^8 oversubscribed run exercised exactly that and completed |
| A memory-ordering walkthrough is missing | Right before this round; [docs/memory-model.md](../docs/memory-model.md) now explains each acquire and release, and GenMC shows each is needed |
| Commit history reads as boilerplate | A matter of taste, not checked. History was not rewritten. This round's commits are small, each labelled Builder or Verifier, and each hot-path commit carries its measured change |
| GitHub username and bio | Not changed; that is the owner's call |

## What needs dedicated hardware

None of these can be measured on this VM, and none is claimed:

- **Hardware counters**: IPC, L1, LLC and TLB misses, branch misses. They need a host or VM that exposes the PMU (bare metal, or a cloud instance with PMU passthrough).
- **`perf c2c`**: false-sharing hit counts need memory-sampling events (PEBS on Intel, SPE on ARM).
- **Tail latency below the hypervisor's floor**: p99.9 and beyond need `isolcpus`, `nohz_full` and `rcu_nocbs` on the measurement cores, the `performance` governor with turbo and C-states fixed, and no other tenants. Then rerun `tools/latency_gate.py` with the same 15-run design; that is the gate that can show a p99.9 change.
- **NUMA effects**: this VM has one node. Cross-socket placement needs a two-socket host.
- **Kernel-bypass I/O**: `io_uring`, `AF_XDP` and DPDK need a real NIC, hugepages and, for DPDK, a bound device. Nothing in this repository does network I/O yet, so there is nothing to bypass; they belong with the telemetry ingestion on the roadmap.
- **ARM64 timing**: the `yield` hint and the 128-byte layout are checked in the assembly and on the macOS CI runner, but their latency effect needs ARM hardware.
- **Arena and slab allocators**: the hot path already allocates nothing, which the guard now enforces. An allocator only becomes worth measuring when message types with variable size arrive.
