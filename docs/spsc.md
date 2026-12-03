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

## Verify

```sh
cmake -S tests/progress_contract -B build/progress -DCMAKE_BUILD_TYPE=Release
cmake --build build/progress --config Release
ctest --test-dir build/progress -C Release --output-on-failure --no-tests=error
cmake -S benchmarks/matched_load -B build/matched -DCMAKE_BUILD_TYPE=Release
cmake --build build/matched --config Release
./build/matched/peak_pulse_spsc_pair
```

With a multi-config generator the executable is in the `Release` subdirectory. Tests check empty/full behavior, preservation of an output on failure, exact FIFO order and payload integrity for 2,050,000 concurrent messages, repeated wrapping, peers held inactive by explicit synchronization, and SDK consumption. The benchmark separately validates every transferred sequence; timing is not a pass/fail gate. The Linux SPSC tests also passed standalone ThreadSanitizer and AddressSanitizer/UndefinedBehaviorSanitizer builds; leak detection was disabled, so no leak-check result is claimed.

## Reference run

[Raw CSV, all fourteen samples](../benchmarks/results/spsc-linux-x86_64-2026-12-03.csv). GCC 14.2 Release, Linux x86-64, shared AMD EPYC host, no affinity pinning. Same capacity (1,024), one sender and one receiver, 64-bit integer payload, 200,000 items of warm-up per queue, seven alternating-order pairs of 10 million delivered items. Retry loops outside both queues yield; the measured interval runs from releasing the producer to completing the final pop. This measures closed-loop throughput, not latency at a fixed arrival rate. It does not establish a performance guarantee or apply to multiple producers/consumers.

| Queue | Median million items/s | Range across samples |
| --- | ---: | ---: |
| SPSC | 115.84 | 69.02–205.31 |
| MPMC | 30.43 | 20.45–38.59 |
