# Comparison with other SPSC queues

`peak_pulse_compare` times `peak_pulse::SpscRingBuffer` against two widely used
single-producer, single-consumer queues:

- [`rigtorp::SPSCQueue`](https://github.com/rigtorp/SPSCQueue) v2.0.1
- [`moodycamel::ReaderWriterQueue`](https://github.com/cameron314/readerwriterqueue) v1.0.7

Both are fetched at exact commits. This folder is its own CMake project, so
the library never depends on them.

## Run it

```sh
cmake -S benchmarks/compare -B build/compare -DCMAKE_BUILD_TYPE=Release
cmake --build build/compare --config Release
./build/compare/peak_pulse_compare --runs 15 --cpus 2,3 --json build/compare/results.json
```

| Option | Default | Meaning |
| --- | --- | --- |
| `--runs N` | 15 | Measured runs per queue |
| `--items N` | 20000000 | Items per throughput run |
| `--round-trips N` | 1000000 | Round trips per latency run |
| `--cpus A,B` | not pinned | Pin the producer to CPU A and the consumer to CPU B (Linux only) |
| `--json PATH` | none | Write every run and the build setup as JSON |
| `--allow-unoptimised` | off | Run a debug or sanitized build, only to check it works |

## Method

- **Throughput.** One thread pushes 0, 1, 2, ... and the other pops. Every
  value is checked to arrive in order, and the queue must be empty at the end.
- **Round trip.** Two queues. One thread sends a value and waits for the other
  to send it back. The result is the mean time of one round trip, which
  includes two hand-offs.
- Each queue is used through its fastest call that never allocates:
  `try_push` and `try_pop`; `try_push`, `front` and `pop`; `try_enqueue` and
  `try_dequeue`. Each holds at least 1,024 items. `ReaderWriterQueue` may hold
  a few more because it rounds its blocks up.
- Threads busy-spin on full and empty. Each run measures all three queues, in
  an order that rotates between runs, after one untimed warm-up pass.
- The program refuses to measure from a build without optimisation and
  `NDEBUG`, or with a sanitizer, and records the compiler and setup in the
  JSON.

## Results

The first full run, on a shared 4-vCPU cloud VM, is in
[`benchmarks/results/compare-linux-x86_64-2026-12-23`](../results/compare-linux-x86_64-2026-12-23/README.md).
On that machine PeakPulse's queue had lower throughput than both
competitors with GCC, and the round-trip times overlapped.
