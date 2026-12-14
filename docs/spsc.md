# PeakPulse SPSC

Use this bounded FIFO to hand off fixed-size records between **one producer and one consumer**, for example from a feed reader to a replay writer. If multiple threads need to push or pop, use the distinct [MPMC queue](product-verification.md#what-the-mpmc-queue-guarantees) and account for its weaker progress contract. Do not put a lock around SPSC and call the result lock-free MPMC.

```cpp
#include <peak_pulse/spsc_ring_buffer.hpp>
#include <cstdint>

struct Event {
  std::uint64_t sequence;
  std::uint32_t kind;
};

peak_pulse::SpscRingBuffer<Event, 1024> channel;

// Producer: false means retry, drop explicitly, or apply backpressure.
const bool accepted = channel.try_push(Event{42, 1});

// Consumer: false leaves the destination unchanged.
Event next{};
const bool received = channel.try_pop(next);
```

## Contract

- Capacity is the number of usable entries (even 1 and non-powers of two work); storage reserves one additional slot. Each endpoint is exclusive to its owning thread. Construct before starting either worker and destroy only after both have stopped.
- The payload must be trivially copyable, trivially copy constructible, and trivially copy assignable. There are no allocation, destructor callbacks, or user-defined copies on the data path. If copying a pointer, the caller owns the lifetime and synchronization of the pointed-to data.
- Each call reads its own index, reads the other side's index only when its cached copy says the queue is full (push) or empty (pop), and makes at most one payload copy and one index store. There are no loops, compare-exchange, waits, or locks. Instantiation rejects targets on which the index atomics are not always lock-free. The algorithm takes a bounded number of steps per call; this is not a wall-clock latency promise, a bounded success guarantee for a retry loop, or a claim about a shared MPMC queue.
- The push publishes the new write index only after constructing the payload. The consumer acquires that index before touching the payload. The consumer releases its read index only after copying, so the producer's acquire prevents overwriting a slot still in use. A cached copy of the other side's index can only lag the real one, so trusting it can only make the queue look fuller or emptier than it is, never the reverse. Each thread is the sole writer of its own index; the relaxed self-load does not publish any data to the peer.
- A paused producer does not prevent the consumer draining already published entries. A paused consumer does not prevent the producer using available capacity. A queue operation returns false when the observed cursor state offers no safe progress; it is not an out-of-band global size check. Buffering does not provide blocking waits, automatic retry, or shutdown coordination.

## Cache-line layout

The producer's `write_` index and the consumer's `read_` index each start a new cache line, so one thread's store does not invalidate the line the other is spinning on. The line size is `spsc_cache_line_size`: 128 bytes on Apple Silicon, whose cores report `hw.cachelinesize = 128`, and 64 bytes elsewhere. On x86-64 the generated code is identical to the 64-byte layout the reference run used.

Padding the slot array onto its own line as well ran about a fifth slower in `spsc_pair` on a 4-vCPU Intel Xeon @ 2.10 GHz Linux VM with GCC 13.3 `-O3` (median 68 vs 89 million items/s over 21 samples each), so the slots still follow `read_` directly. The macOS arm64 workflow publishes the Apple Silicon numbers as a job summary and raw CSV.

## Cached peer indices

Each side keeps a private copy of the other side's index, next to its own index on its own cache line: the producer caches `read_`, the consumer caches `write_`. A call reloads the shared atomic only when its copy says "full" or "empty". Most calls then touch no line that the other core writes, apart from the slot itself. Several well-known SPSC queues do the same; the [memory-model walkthrough](memory-model.md#spsc-spsc_ring_bufferhpp) shows why the orders stay the same and GenMC proves it.

It ships after a gate on the 4-vCPU Xeon VM, run against the previous header with each side pinned to its own vCPU, interleaved, 15 runs each ([raw results](../benchmarks/results/duet-2026-12-14/gate/)):

| Measure | Before | After | Difference, 95% interval | p |
| --- | ---: | ---: | ---: | ---: |
| Throughput, pinned, spinning, no timer reads | 46.8 M items/s | 66.5 M items/s | +12.0 to +32.9 M/s | < 0.001 |
| Throughput, `spsc_pair` (unpinned, `yield`), 35 samples each | 69.4 M items/s | 97.2 M items/s | +12.0 to +42.8 M/s | < 0.001 |
| p50 response at 1 M items/s | 397 ns | 381 ns | −38 to +76 ns | 0.92, no significant difference |
| p99.9 response at 1 M items/s | 4.52 ms | 2.06 ms | −7.39 ms to +0.54 ms | 0.30, no significant difference |

The MPMC queue, which this change does not touch, measured 10.5 and 10.1 M items/s in the same `spsc_pair` runs (p = 0.73), so the gain is not drift in the machine. p99.9 is set by the hypervisor's millisecond stalls ([baseline](../benchmarks/duet_baseline.md)), so this VM cannot show a tail-latency change either way.

An earlier run of `spsc_pair` on an x86-64 VM measured this change at about half the speed (41.5 vs 89.0 M items/s, [raw CSV](../benchmarks/results/spsc-cached-indices-linux-x86_64-2026-12-14.csv)), and the explanation offered then was that a faster consumer hit "empty" and yielded more often. The 35-sample rerun above, on the same kind of VM with the same harness, does not reproduce it, and two Apple M1 (Virtual) CI runs measured it about 1.8 times as fast ([raw CSV](../benchmarks/results/spsc-cached-indices-macos-arm64-2026-12-14.csv)). The earlier result is kept as measured. The macOS arm64 workflow now compares the shipped header with the uncached one on every run, so a reversal on Apple Silicon would show up there.

## Verify

```sh
cmake -S tests/progress_contract -B build/progress -DCMAKE_BUILD_TYPE=Release
cmake --build build/progress --config Release
ctest --test-dir build/progress -C Release --output-on-failure --no-tests=error
cmake -S benchmarks/matched_load -B build/matched -DCMAKE_BUILD_TYPE=Release
cmake --build build/matched --config Release
./build/matched/peak_pulse_spsc_pair
```

With a multi-config generator the executable is in the `Release` subdirectory. Tests check empty/full behavior, preservation of an output on failure, exact FIFO order and payload integrity for 2,050,000 concurrent messages, repeated wrapping, peers held inactive by explicit synchronization, and SDK consumption. The benchmark separately validates every transferred sequence; timing is not a pass/fail gate. `python3 tools/verify.py run spsc-tsan spsc-mutation` runs these tests under ThreadSanitizer and then proves they catch a planted ordering bug; see [verification](verification.md#why-the-mutation-check-exists). [The memory model page](memory-model.md) goes further: the GenMC model checker proves every one of the four acquire and release orders is needed, and the assembly check shows they cost no fences on x86-64 and one `ldar` and one `stlr` per call on ARM64. The Linux SPSC tests also passed a standalone AddressSanitizer/UndefinedBehaviorSanitizer build; leak detection was disabled, so no leak-check result is claimed.

## Reference run

[Raw CSV, all fourteen samples](../benchmarks/results/spsc-linux-x86_64-2026-12-03.csv). GCC 14.2 Release, Linux x86-64, shared AMD EPYC host, no affinity pinning. Same capacity (1,024), one sender and one receiver, 64-bit integer payload, 200,000 items of warm-up per queue, seven alternating-order pairs of 10 million delivered items. Retry loops outside both queues yield; the measured interval runs from releasing the producer to completing the final pop. This measures closed-loop throughput, not latency at a fixed arrival rate. It does not establish a performance guarantee or apply to multiple producers/consumers.

| Queue | Median million items/s | Range across samples |
| --- | ---: | ---: |
| SPSC | 115.84 | 69.02–205.31 |
| MPMC | 30.43 | 20.45–38.59 |
