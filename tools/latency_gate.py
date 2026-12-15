#!/usr/bin/env python3
"""Compare two latency configurations with repeated, interleaved runs.

    python3 tools/latency_gate.py \\
        --a "main=build/latency-main/peak_pulse_latency --cpus 2,3 --mlock" \\
        --b "fix=build/latency/peak_pulse_latency --cpus 2,3 --mlock" \\
        --runs 15 --seconds 4 --out build/gate

Each side is LABEL=COMMAND. Runs alternate A, B, A, B so that drift in the
machine (other tenants, thermal state) lands on both sides equally. Every run
must report "ok": true (no lost or reordered items, no hot-path allocation), or
the gate fails. Every run must also come from an optimised build with NDEBUG
and no sanitizer, as its "build" block records, or the gate refuses it: a
debug or sanitized build is slow in ways that say nothing about the queue.

For each percentile the gate reports the median across runs for each side, a
95% bootstrap interval for the difference of medians (B - A), and a two-sided
Mann-Whitney U test. A difference counts only if p < 0.05. The verdict for the
headline metric (--metric, default p99_9_ns) is one of: improved, regressed,
no significant difference. The thresholds are fixed here on purpose; the gate
has no option to loosen them.

With --throughput the runs use --rate 0 and the gate compares items per
second instead, where higher is better.

Raw JSON from every run is kept under --out, with summary.json and summary.md.
Standard library only.
"""

from __future__ import annotations

import argparse
import json
import math
import random
import shlex
import statistics
import subprocess
import sys
from pathlib import Path

PERCENTILES = ("p50_ns", "p90_ns", "p99_ns", "p99_9_ns", "p99_99_ns", "max_ns")
ALPHA = 0.05
BOOTSTRAP_SAMPLES = 10_000
SEED = 20261214


def build_problem(run: dict) -> str | None:
    """Why a run's numbers can't be used, or None if its build is fit to gate."""
    build = run.get("build")
    if not isinstance(build, dict):
        return "no build block: rebuild peak_pulse_latency from this tree"
    problems = []
    if build.get("optimized") is not True:
        problems.append("not optimised")
    if build.get("ndebug") is not True:
        problems.append("built without NDEBUG")
    if build.get("sanitizers"):
        problems.append(f"built with sanitizer {build['sanitizers']}")
    return ", ".join(problems) or None


def mann_whitney_p(a: list[float], b: list[float]) -> float:
    """Two-sided Mann-Whitney U p-value, normal approximation with tie correction."""
    n1, n2 = len(a), len(b)
    if n1 == 0 or n2 == 0:
        return 1.0
    pooled = sorted((value, side) for side, values in ((0, a), (1, b)) for value in values)
    ranks = [0.0] * len(pooled)
    tie_term = 0.0
    i = 0
    while i < len(pooled):
        j = i
        while j + 1 < len(pooled) and pooled[j + 1][0] == pooled[i][0]:
            j += 1
        rank = (i + j) / 2 + 1
        for k in range(i, j + 1):
            ranks[k] = rank
        t = j - i + 1
        tie_term += t ** 3 - t
        i = j + 1
    r1 = sum(rank for rank, (_, side) in zip(ranks, pooled) if side == 0)
    u1 = r1 - n1 * (n1 + 1) / 2
    mean = n1 * n2 / 2
    n = n1 + n2
    variance = n1 * n2 / 12 * ((n + 1) - tie_term / (n * (n - 1)))
    if variance <= 0:
        return 1.0
    z = (abs(u1 - mean) - 0.5) / math.sqrt(variance)  # continuity correction
    return max(0.0, min(1.0, math.erfc(max(z, 0.0) / math.sqrt(2))))


def bootstrap_median_diff(a: list[float], b: list[float]) -> tuple[float, float]:
    """95% percentile-bootstrap interval for median(b) - median(a)."""
    rng = random.Random(SEED)
    diffs = sorted(
        statistics.median(rng.choices(b, k=len(b))) - statistics.median(rng.choices(a, k=len(a)))
        for _ in range(BOOTSTRAP_SAMPLES))
    return diffs[int(0.025 * len(diffs))], diffs[int(0.975 * len(diffs)) - 1]


def verdict(a: list[float], b: list[float], higher_is_better: bool = False) -> str:
    if mann_whitney_p(a, b) >= ALPHA:
        return "no significant difference"
    better = statistics.median(b) > statistics.median(a)
    return "improved" if better == higher_is_better else "regressed"


def compare(runs_a: list[dict], runs_b: list[dict], series: str) -> dict:
    rows = {}
    if series == "throughput":
        a = [float(run["results"]["items_per_second"]) for run in runs_a]
        b = [float(run["results"]["items_per_second"]) for run in runs_b]
        low, high = bootstrap_median_diff(a, b)
        return {"items_per_second": {"median_a": statistics.median(a), "median_b": statistics.median(b),
                                     "diff_ci95": [low, high], "p_value": mann_whitney_p(a, b),
                                     "verdict": verdict(a, b, higher_is_better=True)}}
    for key in PERCENTILES:
        a = [float(run["results"][series][key]) for run in runs_a]
        b = [float(run["results"][series][key]) for run in runs_b]
        low, high = bootstrap_median_diff(a, b)
        rows[key] = {"median_a": statistics.median(a), "median_b": statistics.median(b),
                     "diff_ci95": [low, high], "p_value": mann_whitney_p(a, b),
                     "verdict": verdict(a, b)}
    return rows


def parse_side(text: str) -> tuple[str, list[str]]:
    label, _, command = text.partition("=")
    if not label or not command:
        raise argparse.ArgumentTypeError("expected LABEL=COMMAND")
    return label, shlex.split(command)


def fmt_rate(value: float) -> str:
    return f"{value / 1e6:.1f} M/s"


def fmt_ns(value: float) -> str:
    if value >= 1e6:
        return f"{value / 1e6:.2f} ms"
    if value >= 1e3:
        return f"{value / 1e3:.1f} µs"
    return f"{value:.0f} ns"


def markdown(label_a: str, label_b: str, table: dict, series: str) -> str:
    lines = [f"| {series} | {label_a} median | {label_b} median | B − A, 95% CI | p | Verdict |",
             "| --- | ---: | ---: | ---: | ---: | --- |"]
    fmt = fmt_rate if series == "throughput" else fmt_ns
    for key, row in table.items():
        low, high = row["diff_ci95"]
        sign = lambda v: ("+" if v > 0 else "−" if v < 0 else "") + fmt(abs(v))
        lines.append(f"| {key.removesuffix('_ns').replace('_', '.')} | {fmt(row['median_a'])} | "
                     f"{fmt(row['median_b'])} | {sign(low)} to {sign(high)} | "
                     f"{row['p_value']:.3f} | {row['verdict']} |")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--a", required=True, type=parse_side, help="LABEL=COMMAND (baseline)")
    parser.add_argument("--b", required=True, type=parse_side, help="LABEL=COMMAND (candidate)")
    parser.add_argument("--runs", type=int, default=15)
    parser.add_argument("--seconds", type=float, default=4.0)
    parser.add_argument("--series", default="response", choices=("response", "service"),
                        help="response: from when each item was due (default); service: from its push")
    parser.add_argument("--metric", default="p99_9_ns", choices=PERCENTILES)
    parser.add_argument("--throughput", action="store_true",
                        help="run with --rate 0 and compare items per second")
    parser.add_argument("--out", type=Path, default=Path("build/gate"))
    args = parser.parse_args(argv)
    if args.runs < 5:
        parser.error("--runs must be at least 5; fewer cannot reach p < 0.05")
    (label_a, cmd_a), (label_b, cmd_b) = args.a, args.b
    if args.throughput:
        cmd_a, cmd_b = cmd_a + ["--rate", "0"], cmd_b + ["--rate", "0"]
        args.series, args.metric = "throughput", "items_per_second"
    args.out.mkdir(parents=True, exist_ok=True)
    runs = {label_a: [], label_b: []}
    failures = []
    for i in range(args.runs):
        for label, cmd in ((label_a, cmd_a), (label_b, cmd_b)):
            path = args.out / f"{label}-{i:02d}.json"
            proc = subprocess.run(cmd + ["--seconds", str(args.seconds), "--label", label,
                                         "--json", str(path)], capture_output=True, text=True)
            run = json.loads(path.read_text()) if path.exists() else {"ok": False}
            if proc.returncode != 0 or not run.get("ok"):
                failures.append(f"{label} run {i}: exit {proc.returncode}, {proc.stderr.strip()[:200]}")
            elif problem := build_problem(run):
                failures.append(f"{label} run {i}: {problem}")
            runs[label].append(run)
            if not run.get("results"):
                print(f"{label:>10} run {i + 1:2}/{args.runs}: no result", flush=True)
            elif args.throughput:
                print(f"{label:>10} run {i + 1:2}/{args.runs}: "
                      f"{fmt_rate(run['results']['items_per_second'])}", flush=True)
            else:
                print(f"{label:>10} run {i + 1:2}/{args.runs}: "
                      f"{args.series} p50 {fmt_ns(run['results'][args.series]['p50_ns'])}, "
                      f"p99.9 {fmt_ns(run['results'][args.series]['p99_9_ns'])}", flush=True)
    if failures:
        print("GATE FAILED: a run lost, reordered or allocated, or came from an unfit build",
              *failures, sep="\n  ")
        return 1
    table = compare(runs[label_a], runs[label_b], args.series)
    headline = table[args.metric]["verdict"]
    summary = {"a": {"label": label_a, "command": cmd_a}, "b": {"label": label_b, "command": cmd_b},
               "runs_each": args.runs, "seconds": args.seconds, "series": args.series,
               "alpha": ALPHA, "metric": args.metric, "verdict": headline, "table": table}
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    md = markdown(label_a, label_b, table, args.series)
    (args.out / "summary.md").write_text(md)
    print(md)
    print(f"{args.metric}: {headline}")
    return 1 if headline == "regressed" else 0


if __name__ == "__main__":
    sys.exit(main())
