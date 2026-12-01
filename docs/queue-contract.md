# Queue contracts and performance evidence

MPMC uses reservation followed by publication. A stalled owner can prevent progress; try_pop can report unavailable even when a successor has published. Full/empty failures are not linearizable occupancy observations. Approximate size counts reservations, not visible items; do not use it to decide when to shut down. Join all participants before destruction. Nothrow payload operations are required, but nothrow does not imply allocation-free or bounded latency.

SPSC requires exactly one producer and one consumer. Prefer it for dedicated pipeline stages. The default MPMC layout retains padded slots; opt in to compact slots using the third template parameter false. The public cache alignment is fixed at 64 bytes for stable layout across compiler target flags; this is not a guarantee about physical cache lines.

The stress test independently checks delivery IDs, without forcing completion order. The dedicated SPSC test checks FIFO, and the MPMC stalled-head test records the intentionally weak failure contract. Remaining verification includes a multi-producer/single-consumer ordering test, counter rollover injection, model checking, sanitizers on real runners, and ARM64.

Existing benchmark tooling already supports affinity, paced latency runs and p99.99 reporting. Do not claim measured improvements until comparing layouts and queue types on pinned, isolated hardware, reporting workload, compiler and allocation behavior. Timed warmup checksums alone are not proof of exactly-once delivery. Memory pools and deterministic journal/replay are separate components requiring specifications and dedicated tests.
