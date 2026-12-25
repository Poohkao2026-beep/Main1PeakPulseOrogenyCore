# SPSC comparison, Linux x86-64, 23 December 2026

Raw output of `benchmarks/compare` at queue commit `697b7fb`, with the harness
from the commit that added this folder.

| | |
| --- | --- |
| Machine | Intel Xeon @ 2.10 GHz, 4 vCPUs, KVM guest on a shared cloud host, Linux 6.18 (`lscpu.txt`, `uname.txt`) |
| Compilers | GCC 13.3.0 and Clang 18.1.3, CMake `Release` (`-O3 -DNDEBUG`), no LTO, no `-march` |
| Payload and capacity | `std::uint64_t`, room for at least 1,024 items in each queue |
| Waiting | Busy spin on full and empty, no yield or pause |
| Runs | 15 per queue, order rotated each run, after one untimed warm-up pass |
| Per run | 20 million items for throughput; 1 million round trips |

| File | Setup |
| --- | --- |
| `pinned-gcc.*` | GCC, producer on CPU 2, consumer on CPU 3 (`--cpus 2,3`) |
| `unpinned-gcc.*` | GCC, threads not pinned |
| `pinned-clang.*` | Clang, `--cpus 2,3` |

Every run validated: each item arrived in order and the queue was empty at the
end; each round trip returned the value sent.

## Results

Median of 15 runs, with the slowest and fastest run.

**Throughput, million items/s (higher is better)**

| Queue | GCC, pinned | GCC, unpinned | Clang, pinned |
| --- | ---: | ---: | ---: |
| `peak_pulse::SpscRingBuffer` | 125.5 (49.4–148.9) | 71.1 (20.6–124.0) | 96.9 (55.0–123.8) |
| `rigtorp::SPSCQueue` v2.0.1 | 178.7 (135.9–215.2) | 127.3 (36.5–455.1) | 27.2 (20.4–100.6) |
| `moodycamel::ReaderWriterQueue` v1.0.7 | **214.0** (204.0–232.5) | **167.6** (32.1–223.2) | **198.2** (73.4–239.0) |

**Round trip through two queues, mean ns (lower is better)**

| Queue | GCC, pinned | GCC, unpinned | Clang, pinned |
| --- | ---: | ---: | ---: |
| `peak_pulse::SpscRingBuffer` | 632.5 (479.0–699.0) | 540.9 (481.0–659.4) | 710.9 (628.6–770.0) |
| `rigtorp::SPSCQueue` v2.0.1 | 646.1 (578.8–684.7) | 621.3 (498.2–698.6) | 748.8 (699.5–792.5) |
| `moodycamel::ReaderWriterQueue` v1.0.7 | 650.5 (520.1–716.5) | 531.0 (499.6–632.1) | 701.3 (660.7–796.7) |

## What this shows, and what it does not

- On this machine, PeakPulse's SPSC queue moved fewer items per second than
  `moodycamel::ReaderWriterQueue` in every setup, and fewer than
  `rigtorp::SPSCQueue` with GCC.
- Round-trip times of all three overlap. The ranges are wider than the gaps
  between medians, so this run does not rank them.
- PeakPulse's pinned GCC throughput spread from 49 to 149 million items/s,
  while moodycamel's stayed between 204 and 233. Why it varies so much is not
  known; it is worth measuring on dedicated hardware with
  `tools/latency_gate.py` before drawing a conclusion.
- `rigtorp::SPSCQueue` built with Clang ran at about a seventh of its GCC
  speed in most runs. The cause was not investigated, so treat that column
  with care.
- This is one shared VM with noisy neighbours. It is a reproducible data
  point, not a general ranking.
