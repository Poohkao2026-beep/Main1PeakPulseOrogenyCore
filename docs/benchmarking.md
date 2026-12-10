# Performance harness methodology

`peak_pulse_perf` runs the bounded ring buffer and a `std::mutex` +
`std::deque` baseline with the same producer/consumer topology and item
validation. Throughput repetitions are calibrated to the requested duration;
a separate warmup runs before each measured repetition.
Latency samples use an open-loop producer schedule and record the time at
push intent, so producer delays do not reset the schedule. The four offered
rates are 25%, 50%, 75%, and 90% of the measured median throughput.

The fixed-seed bootstrap resamples repetition medians to estimate a 95%
confidence interval. Reported latency percentiles are upper bounds from a
logarithmic histogram with 128 subdivisions per power-of-two range; `max_ns`
is the observed maximum.

The validation depends on the run type. Fixed-count calibration, measured
throughput, and latency runs check that every expected ID is delivered once,
and verify the delivered count and XOR checksum. Timed warmups check aggregate
counts and XOR without tracking each ID; matching aggregates cannot establish
per-item uniqueness.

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
allocate. The checked-in [`perf-results.json`](../benchmarks/results/perf-results.json) is a short, unpinned Windows
sample (three repetitions with a 0.1-second requested duration) intended to
exercise the output and chart pipeline, not to support a general performance
claim. The throughput chart compares workload shapes with different thread
counts; it is not a controlled single-topology scaling study.
