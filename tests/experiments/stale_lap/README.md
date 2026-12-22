# Stale-lap experiment

A standalone check of one question: when the producer's publishing store is
weakened from `release` to `relaxed`, what does the consumer actually read?

It includes `include/peak_pulse/spsc_ring_buffer.hpp` unchanged. The weakened
build uses the header's own `PEAK_PULSE_SPSC_MUTATE_WEAKEN_ORDER` switch, so no
queue code is edited. `SpscRingBuffer<Msg, 16>` has 17 slots (capacity + 1).
Each message repeats its sequence number in four words, so every wrong read is
sorted into one of:

- `lap_old`: an intact message from 17·k positions earlier (k laps of the ring)
- `unwritten`: all zero, a slot that had never been written
- `mixed`: words from two different messages
- `other`: anything else

```sh
tests/experiments/stale_lap/run.sh include 10 20000000 g++
```

x86-64 is expected to show nothing wrong: its stores are not reordered with
each other, and at -O2 the two builds compile to the same code. The
`stale-lap-experiment` workflow runs it on arm64 Linux and Apple Silicon.
This is an experiment, not a test of the shipped queue: the shipped build
uses `release` and must show zero wrong reads.
