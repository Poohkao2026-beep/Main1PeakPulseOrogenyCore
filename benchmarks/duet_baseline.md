# Duet baseline: `main` at c2f0b9e, 14 December 2026

Written by the verifier role before any fix. Raw output for every number is in [`results/duet-2026-12-14/baseline/`](results/duet-2026-12-14/baseline/).

## Machine

Firecracker cloud VM: 4 vCPUs of an Intel Xeon @ 2.10 GHz, one thread per core, one NUMA node, Linux 6.18, `tsc` clocksource, no `cpufreq` (the host controls frequency), no isolated CPUs, transparent huge pages on `madvise`. GCC 13.3, `-O3 -DNDEBUG`, run as root so `mlockall` succeeds.

**No hardware performance counters.** `perf stat -d -d` reports `<not supported>` for cycles, instructions, branches and every cache and TLB event, and `perf c2c record` fails with "memory events not supported": the hypervisor does not expose the PMU. So this baseline has **no IPC, L1, LLC or HITM numbers**. They need bare metal (see the hardware section of the audit report). The software counters work and are used below.

## Checks

| Check | Result |
| --- | --- |
| `python3 tools/verify.py run --all` (release, ASan+UBSan, TSan, MPMC mutation, SPSC TSan, SPSC mutation) | VERIFIED, 6 of 6 |
| Heap allocations while producer and consumer run (global `operator new` counter) | 0 in all 40 latency runs |
| Page faults while running, with `mlockall` and pre-faulted queue and histograms | 0 minor, 0 major in every run |
| Hot-loop disassembly (`objdump -d -C`, [`objdump-hot-loops.txt`](results/duet-2026-12-14/baseline/objdump-hot-loops.txt)) | No call to `malloc` or `operator new`. SPSC: no `lock`, `mfence` or `xchg` (one `lock add` is the start barrier; `xchg %ax,%ax` is a 2-byte nop). MPMC: `lock cmpxchg` for the slot claim only |

## The machine's own stalls

A pinned thread that does nothing but read the TSC in a loop (`peak_pulse_latency --queue none`) records every gap. Three 5-second runs on each measurement CPU:

| | CPU 2 | CPU 3 |
| --- | ---: | ---: |
| Time lost to stalls over 1 µs | 4.1 to 4.6% | 4.6 to 4.9% |
| Stalls over 1 µs per second | about 3,200 | about 3,400 |
| Median stall | 7 to 9 µs | 6 to 9 µs |
| Longest stall | 2.3 to 2.7 ms | 2.0 to 2.9 ms |

Each thread saw only 3 to 8 involuntary context switches in 4 seconds, so almost all of this is the hypervisor taking the vCPU away, which the guest cannot prevent. **Any p99.9 above a few hundred items per stall is set by these stalls, not by the queue.**

## Latency, SPSC, 1 million items per second

`peak_pulse_latency` offers items on a fixed schedule and measures **response** from when each item was due, so a stalled producer cannot hide its backlog. **Service** is measured from the actual push, the way the old harness does. Medians of the per-run percentiles, 4 s per run after a 1 s warm-up, about 4 million samples per run.

| Setup | Runs | p50 | p90 | p99 | p99.9 | p99.99 | max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Pinned to CPUs 2 and 3, spin with `pause`, `mlockall`, TSC: response | 15 | 411 ns | 603 ns | 200 µs | 2.85 ms | 4.11 ms | 4.48 ms |
| Same runs, service (send-time stamp) | 15 | 391 ns | 579 ns | 37.9 µs | 1.13 ms | 2.61 ms | 2.94 ms |
| Unpinned, `sched_yield`, `steady_clock`: response | 5 | 707 ns | 1.20 µs | 1.33 ms | 10.5 ms | 13.7 ms | 14.1 ms |
| MPMC, pinned, spin: response | 5 | 271 ns | 491 ns | 473 µs | 3.92 ms | 5.96 ms | 6.26 ms |

Timer costs on this VM: `rdtsc` 14.3 ns per read, `steady_clock::now()` 25 to 29 ns.

Throughput, SPSC, pinned, spinning, back to back with no timer reads (`--rate 0`), 15 runs: median **39.2 million items per second** (26 to 46 for 13 of 15 runs, with outliers of 59 and 164).

## The old harness on the same VM

`peak_pulse_perf --scenario mpsc --producers 2 --consumers 1 --pin`, the configuration behind the README's 17.9 µs p99 ([raw](results/duet-2026-12-14/baseline/peak_pulse_perf-mpsc-2p1c.json)). At 25% load it reports p99 15.4 µs, p99.9 26.8 µs and a **maximum of 27.3 µs**, on a machine whose vCPUs stall for up to 2.9 ms about 3,300 times a second.

## Findings

**Top tail-latency risk: the published latency numbers cannot see the tail.** Two flaws in `benchmarks/mainperformance.cpp` compound:

1. **Coordinated omission.** The producer sleeps until `next_due`, then stamps the item with `Clock::now()`, the time it actually sent. When a push blocks or the thread is preempted, every delayed item is stamped late, so the wait never appears. In the runs above, the send-time stamp reports a p99.9 2.5 times lower than the due-time stamp.
2. **A window of about 10 ms.** Each load runs `max(1000, items / 10)` items per producer: with the README's `--items 100000`, 20,000 items, about 8 ms at the 50% load. A 4-second run catches the VM's millisecond stalls; an 8 ms run almost never does.

So the README's p99 of 17.9 µs is a real measurement of something narrow: the queue plus scheduling, between stalls, measured from the send. It is not a tail latency a caller would see on this VM.

**Top bottleneck: each SPSC call reloads the other side's index.** `try_push` loads `read_` and `try_pop` loads `write_` on every call, and each of those lines is written by the other core, so nearly every call takes a cache-line transfer. A screen with the existing [cached-indices patch](experiments/spsc-cached-indices.patch) (each side keeps its last view and reloads only when the queue looks full or empty) ran at a median of 68 versus 44 million items per second over 8 runs each, pinned and spinning. That contradicts the earlier unpinned `spsc_pair` result recorded in `docs/spsc.md`, which this round must settle with a proper gate.

**Second, not fixed this round:** at low load the SPSC hand-off (p50 411 ns) is slower than MPMC's (271 ns). The SPSC consumer learns of an item from `write_`, then fetches the slot from another line, two transfers in sequence; MPMC keeps the sequence number in the slot's own line, so one transfer brings both. Fixing it means a per-slot flag in SPSC, a larger design change that deserves its own gated pull request.
