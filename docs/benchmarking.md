# Performance harness methodology

`peak_pulse_perf` runs the bounded ring buffer and a `std::mutex` +
`std::deque` baseline with the same producer/consumer topology and item
validation. Throughput repetitions are calibrated to the requested duration;
a separate warmup runs before each measured repetition.
Latency samples use an open-loop producer schedule, and each item's latency
counts from the time it was **due** on that schedule, not from when the
producer sent it. Stamping the send time, as this harness did before
December 2026, hides every delay that held the producer back (coordinated
omission): a stall of 2 ms delays hundreds of items, but each is stamped
after the stall and looks fast. The four offered rates are 25%, 50%, 75%,
and 90% of the measured median throughput, and each runs for `--latency-sec`
seconds (default 1), long enough to meet the machine's rare stalls; it used to
run a fixed tenth of `--items`, about 10 ms.

With `--pin`, producers sleep only until 200 µs before an item is due and
spin with `SpinBackoff` (`pause` on x86-64, `yield` on ARM64) the rest of the
way, so the kernel's timer slack does not count against the queue. Unpinned
producers sleep to the due time, and their latencies include that slack.

The change raised the measured tails by one to two orders of magnitude on the
same VM, because it now counts what was there all along. Before and after,
`--scenario mpsc --producers 2 --consumers 1 --pin`, ring buffer at 50% load,
medians of 5 interleaved runs ([raw](../benchmarks/results/duet-2026-12-14/gate/old-harness-co-fix/)):

| Latency from | p50 | p99 | p99.9 | max |
| --- | ---: | ---: | ---: | ---: |
| Send time, about 10 ms window (before) | 3.0 µs | 28.9 µs | 43.0 µs | 47.4 µs |
| Due time, 1 s window (now) | 0.8 µs | 811 µs | 2.46 ms | 3.44 ms |

All four changes are significant (Mann-Whitney, p = 0.012 to 0.022). The p50
fell because a pinned producer no longer oversleeps. In the same runs the
`std::mutex` + `std::deque` baseline did not keep up at 50% of its own
measured throughput: its median p50 grew to 189 ms, a backlog that the send-time stamp
reported as 42 µs. Numbers recorded with the old stamp, including the
13 December 2026 results in the README, understate the tail for both queues.

The fixed-seed bootstrap resamples repetition medians to estimate a 95%
confidence interval. Reported latency percentiles are upper bounds from a
logarithmic histogram with 128 subdivisions per power-of-two range; `max_ns`
is the observed maximum.

The validation depends on the run type. Fixed-count calibration, measured
throughput, and latency runs check that every expected ID is delivered once,
and verify the delivered count and XOR checksum. Timed warmups check aggregate
counts and XOR without tracking each ID; matching aggregates cannot establish
per-item uniqueness.

## Every number with its setup

`peak_pulse_latency` writes a `machine` block into each JSON result: CPU model,
microcode, whether it runs under a hypervisor, each cache level's size and the
CPUs that share it, whether SMT is on, the Intel turbo setting where Linux shows
it (on macOS: the chip, its performance and efficiency core counts and cache
sizes), and the payload size and queue capacity. The `build` block records the
compiler, its version and the exact flags, next to the optimised, `NDEBUG` and
sanitizer facts the latency gate checks.

`tools/bench_report.py` turns a folder of results into its README:

```sh
python3 tools/bench_report.py benchmarks/results/<run>/*.json > benchmarks/results/<run>/README.md
python3 tools/bench_report.py --series service benchmarks/results/<run>/*.json
```

The report prints the setup from the files themselves, the median across runs
of p50, p90, p99, p99.9, p99.99 and max, the p99.99 in timer ticks, and every
run on its own line with a link to its JSON. It refuses a failed run, a build
the latency gate would refuse, and files from more than one machine or build,
so a table cannot quietly mix a laptop with a server. The first folder made this
way is [latency-linux-x86_64-2026-12-15](../benchmarks/results/latency-linux-x86_64-2026-12-15/),
with notes on why its tails are long.

## Recommended collection procedure

Use a Release build and keep the generated JSON, CSV, and environment
metadata together. For a more stable comparison, collect at least 30
repetitions and use a longer duration than the smoke-test sample.

From the repository root, run this in PowerShell. The script chooses the
correct executable path for your CMake generator and writes results under the
ignored `build/` directory, not over the checked-in sample.

```powershell
cmake --preset release
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }

cmake --build --preset release --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw 'CMake build failed.' }

$buildDir = '.\build\release'
$multiConfig = Select-String -Path "$buildDir\CMakeCache.txt" -Pattern '^CMAKE_CONFIGURATION_TYPES:STRING=.+' -Quiet
$exe = if ($multiConfig) {
    "$buildDir\Release\peak_pulse_perf.exe"
} else {
    "$buildDir\peak_pulse_perf.exe"
}
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing executable: $exe" }

$outDir = "$buildDir\measurements"
New-Item -ItemType Directory -Path $outDir -Force | Out-Null
& $exe --scenario all --producers 4 --consumers 4 --capacity 1024 --items 100000 --duration-sec 5 --warmup-sec 2 --repetitions 30 --pin --seed 42 --json "$outDir\perf-results.json" --csv "$outDir\perf-results.csv"
if ($LASTEXITCODE -ne 0) { throw 'Benchmark failed; do not use this output.' }

```

To generate charts, run this in the same PowerShell session:

```powershell
python -m pip install -r tools\requirements.txt
if ($LASTEXITCODE -ne 0) { throw 'Plotting dependencies could not be installed.' }
python tools\plot_perf.py "$outDir\perf-results.json" --output-dir "$outDir\img"
```

For defensible comparisons, run on an otherwise idle machine, pin workers to
available cores, keep the same CPU governor/power profile, and keep both runs
on the same NUMA node. Record those settings alongside the JSON; the harness
captures CPU model and logical-core count but does not select NUMA nodes,
change frequency governors, or collect hardware counters. On Linux, external
`perf stat` collection can be used, but its results are not currently part of
the JSON schema.

The `std::deque` baseline may allocate while pushing; that allocator cost is
part of the baseline being measured. The ring-buffer hot path itself does not
allocate. The checked-in `perf-results.json` is a short, unpinned Windows
sample (three repetitions with a 0.1-second requested duration) intended to
exercise the output and chart pipeline, not to support a general performance
claim. The throughput chart compares workload shapes with different thread
counts; it is not a controlled single-topology scaling study.
