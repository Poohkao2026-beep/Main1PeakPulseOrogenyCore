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
- Each call performs two loads, at most one payload copy and one store, and no loops, compare-exchange, waits, or locks. Instantiation rejects targets on which the index atomics are not always lock-free. The algorithm takes a bounded number of steps per call; this is not a wall-clock latency promise, a bounded success guarantee for a retry loop, or a claim about a shared MPMC queue.
- The push publishes the new write index only after constructing the payload. The consumer acquires that index before touching the payload. The consumer releases its read index only after copying, so the producer's acquire prevents overwriting a slot still in use. Each thread is the sole writer of its own index; the relaxed self-load does not publish any data to the peer.
- A paused producer does not prevent the consumer draining already published entries. A paused consumer does not prevent the producer using available capacity. A queue operation returns false when the observed cursor state offers no safe progress; it is not an out-of-band global size check. Buffering does not provide blocking waits, automatic retry, or shutdown coordination.

## Cache-line layout

The producer's `write_` index and the consumer's `read_` index each start a new cache line, so one thread's store does not invalidate the line the other is spinning on. The line size is `spsc_cache_line_size`: 128 bytes on Apple Silicon, whose cores report `hw.cachelinesize = 128`, and 64 bytes elsewhere. On x86-64 the generated code is identical to the 64-byte layout the reference run used.

Padding the slot array onto its own line as well ran about a fifth slower in `spsc_pair` on a 4-vCPU Intel Xeon @ 2.10 GHz Linux VM with GCC 13.3 `-O3` (median 68 vs 89 million items/s over 21 samples each), so the slots still follow `read_` directly. The macOS arm64 workflow publishes the Apple Silicon numbers as a job summary and raw CSV.

## Measured, not shipped yet: cached peer indices

Several well-known SPSC queues keep a private copy of the other side's index and reload the shared atomic only when the copy says "full" or "empty", which saves a cross-core load on most calls. [`benchmarks/experiments/spsc-cached-indices.patch`](../benchmarks/experiments/spsc-cached-indices.patch) applies that change to this queue. It passes the contract tests under ThreadSanitizer, but in `spsc_pair` on the same Xeon VM it was about half as fast: median 41.5 vs 89.0 million items/s over 21 interleaved samples each, while the unchanged MPMC queue measured 13.9 in both builds ([raw CSV](../benchmarks/results/spsc-cached-indices-linux-x86_64-2026-12-14.csv)). Counting failed calls showed why in this harness: the consumer, no longer slowed by its own reloads, caught up and hit "empty" several times as often, and each miss costs a `yield`.

On Apple Silicon the result reverses. The macOS arm64 workflow runs the patch beside the shipped layout on the same runner, and on two runs (an Apple M1 (Virtual) GitHub runner with 3 vCPUs, macOS 26.7.3, Apple clang 21) the cached version was the faster SPSC queue both times:

| CI run | Shipped, 128-byte padding | 64-byte padding | Cached peer indices |
| --- | ---: | ---: | ---: |
| `eb87dd6` | 38.6 | 34.3 | 66.8 |
| `47d2678` | 36.6 | 32.9 | 70.4 |

Median million items/s, 14 samples per cell ([raw CSV](../benchmarks/results/spsc-cached-indices-macos-arm64-2026-12-14.csv)). Both machines are shared virtual machines, so neither result is a statement about dedicated hardware, and a change that halves throughput on one platform is not shipped on the strength of two CI runs on the other. Shipping it for Apple arm64 only would mean two code paths, each covered by the CI of its own platform; that is a decision for a follow-up with measurements on real hardware.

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
