# Notes on the 15 December latency run

Written by hand. The numbers are in [README.md](README.md), which
`tools/bench_report.py` generates from the JSON files in this folder.

## What it shows

- **The middle of the distribution is the queue.** With both threads pinned and
  spinning, half of all items cross in about 270 ns (MPMC) to 600 ns (SPSC)
  from when they were due, and nine in ten within 400 to 750 ns. The SPSC
  median is above the MPMC one, as it was in the 14 December baseline
  (about 410 ns against 270 ns). It is also higher than that baseline, while
  the MPMC median is unchanged. Nothing in these files explains either gap
  yet, so treat the SPSC median as uncertain by a few hundred nanoseconds on
  this machine.
- **The tail is this machine, not the queue.** From p99 up, the numbers run to
  milliseconds. The machine is a 4-vCPU cloud virtual machine, the pinned CPUs
  are not isolated from the kernel, and every run records 4 to 13 involuntary
  context switches on each pinned thread (see `producer_thread` and
  `consumer_thread` in the JSON). A switch of a few milliseconds stalls the
  producer, every item due in that time is late, and the response series counts
  all of them, because it is measured from the due time. The service series,
  measured from the actual push, has a shorter tail for the same reason.
- **Nothing here is a claim about bare metal.** p99.99 on an isolated,
  fixed-frequency core needs the tuned-machine steps in
  [docs/tamper-resistance.md](../../../docs/tamper-resistance.md), and those
  could not be applied to this VM.

## Checks every file passed

- built `-O3 -DNDEBUG`, no sanitizer (the `build` block)
- every produced ID delivered once and in order (`order_ok`)
- no heap allocation on the hot path (`hot_path_allocations` is 0)
- serialized timer reads, calibrated per run (the `timer` block)

## How it was taken

```sh
cmake -S benchmarks/latency -B build/latency-evidence \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++
cmake --build build/latency-evidence -j4
for i in 1 2 3 4 5; do
  for q in spsc mpmc; do
    build/latency-evidence/peak_pulse_latency --queue $q --rate 1000000 \
      --seconds 5 --warmup-seconds 1 --wait spin --timer tsc \
      --cpus 2,3 --mlock --label "$q-1M-pinned-spin-$i" \
      --json benchmarks/results/latency-linux-x86_64-2026-12-15/$q-1M-pinned-spin-$i.json
  done
done
python3 tools/bench_report.py benchmarks/results/latency-linux-x86_64-2026-12-15/*.json
```

SPSC and MPMC runs alternate, so drift on the machine falls on both queues
alike. No other benchmark or build ran at the same time.
