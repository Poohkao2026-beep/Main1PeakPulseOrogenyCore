# Tiny-ring MPMC evidence and follow-on gates

This standalone harness adds concurrent coverage to the shipped `MpmcRingBuffer`, not a copied model. It complements the existing large 4P/4C exact-ID test and sequential move/destruction tests. It does not change the queue, a public API, a memory order, allocation behavior, or build configuration.

Run from the repo root:

```sh
g++ -std=c++20 -pthread -O2 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wold-style-cast -Werror -Iinclude tests/adversarial/mpmc_tiny_capacity_lifetime.cpp -o /tmp/peakpulse-tiny
timeout 40s /tmp/peakpulse-tiny
```

Use the same source with `-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined`, or separately `-fsanitize=thread`. On systems without GNU `timeout`, supervise the process with an equivalent external deadline. A stalled call can prevent the in-process deadline from running.

The harness uses 2/4 slots and 2P/1C, 1P/2C, 2P/2C and 4P/4C roles. Each case checks exact per-ID delivery, a non-atomic payload integrity word, ownership transfer on success but not rejection, destruction exactly once, and destructor drain only after quiescence. Per-producer FIFO is observed by the one consumer where applicable; concurrent consumer completion order is not an enqueue/dequeue linearization oracle. This is slot-index reuse, not a full-width `size_t` rollover test. It is finite stress evidence, not a weak-memory proof or a lock-free claim.

Local baseline: commit `697b7fb173de9e2afa42fca4aaf1b66597c7e0f0`, header blob `0cb1b3bc8cb853112d2adfa73492a6ef0a2d79e1`, Linux GCC 14.2. Five optimized executions, one ASan/UBSan execution and one TSan execution together checked 1,032,192 deliveries (plus destructor-only tokens). LeakSanitizer could not start in the traced executor; ASan/UBSan was then run with leak detection off. The full repository verifier remains a separate gate, and this harness is not a substitute.

## Execution sequence

1. Correctness first. Green the existing clean verifier gates plus the tiny-ring harness on Linux x86-64 and arm64; repeat macOS arm64 when its unavailable/canceled runner can provide fresh evidence. No quota override. The MPMC GenMC gap remains: the published C++ header's `<thread>`/`<memory>` conflict with GenMC pthread support. Prototype checker-side compatibility or a bounded 2P/1C and 1P/2C projection with a mechanical correspondence/mutation check; label a projection as such unless it checks the real header. Separately test stalled reservation/reuse and bounded modular rollover, and require non-vacuity plus release/acquire mutation detection.
2. Benchmark on an idle pinned host. The current harness already timestamps scheduled due time, and pinned producers already use `SpinBackoff` near the deadline. Do not re-use old send-time/yield VM p99 values as current evidence. Compare the same absolute offered rates, workload and wait policy; retain individual trials, environment/affinity logs, clock resolution, loss/backpressure, p50/p99/p99.9 and uncertainty. Match both queues' load in the 2P/1C case before discussing a specialized variant. Hardware counters are a host capability, not a guess.
3. Prototype MPSC or batching only if the controlled baseline identifies a bottleneck and the owner approves a separate Builder change. Write lifetime, ordering, partial-batch, overflow and shutdown contracts and tests before a new API or pool. Keep the 3D solver, NUMA/hugepages, bindings and package release downstream of queue/telemetry proof and validated demand.
