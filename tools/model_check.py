#!/usr/bin/env python3
"""Prove the SPSC queue's memory orders with the GenMC model checker.

    python3 tools/model_check.py --genmc /path/to/genmc

GenMC (https://github.com/MPI-SWS/genmc) explores every execution a memory
model allows for a small program, instead of sampling them like a stress test
under ThreadSanitizer. This script runs tests/model_check/spsc_genmc.cpp
against the shipped header and against one mutant per atomic operation:

  * The shipped header must pass under RC11 (the C++ memory model), IMM (the
    model GenMC uses for hardware that is weaker than x86, which compiles
    soundly to ARMv8 and POWER), TSO (x86-64) and ARMv8, at every bound.
  * Each mutant weakens exactly one acquire or release to relaxed. It must
    fail under RC11 and under IMM. Together these show that every order the
    queue uses is needed, not only that the orders it uses are enough.

The header is copied to a temporary directory and edited there; include/ is
never changed. Results go to build/model_check/report.json.

Standard library only. Exit status is 0 only when every run ends as expected.
"""

from __future__ import annotations

import argparse
import dataclasses
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = Path("peak_pulse") / "spsc_ring_buffer.hpp"
HARNESS = ROOT / "tests" / "model_check" / "spsc_genmc.cpp"
DEFAULT_OUT = ROOT / "build" / "model_check"

# GenMC ships its own <atomic>, in which is_always_lock_free is not a constant
# expression, so the header's static_assert on it cannot compile there. The
# assert guards portability, not ordering, so the model-checking copy drops it.
COMPAT_EDITS: tuple[tuple[str, str], ...] = (
    ("  static_assert(std::atomic<std::size_t>::is_always_lock_free,\n"
     "                \"SpscRingBuffer requires always-lock-free size_t atomics\");\n",
     ""),
)


@dataclasses.dataclass(frozen=True)
class Mutant:
    name: str
    weakens: str
    old: str
    new: str


MUTANTS: tuple[Mutant, ...] = (
    Mutant("producer-acquire", "the producer's acquire load of read_",
           "if (next == read_.load(std::memory_order_acquire)) return false;",
           "if (next == read_.load(std::memory_order_relaxed)) return false;"),
    Mutant("producer-release", "the producer's release store of write_",
           "static constexpr auto publish_order = std::memory_order_release;",
           "static constexpr auto publish_order = std::memory_order_relaxed;"),
    Mutant("consumer-acquire", "the consumer's acquire load of write_",
           "if (read == write_.load(std::memory_order_acquire)) return false;",
           "if (read == write_.load(std::memory_order_relaxed)) return false;"),
    Mutant("consumer-release", "the consumer's release store of read_",
           "read_.store(advance(read), std::memory_order_release);",
           "read_.store(advance(read), std::memory_order_relaxed);"),
)

# (capacity, items). Capacity 1 forces the producer to wait on every item;
# larger capacities let it run ahead and wrap around the ring.
BOUNDS: tuple[tuple[int, int], ...] = ((1, 4), (2, 4), (3, 5))
SHIPPED_MODELS = ("rc11", "imm", "tso", "arm8")
MUTANT_MODELS = ("rc11", "imm")
MUTANT_BOUND = (2, 4)


def apply_edits(text: str, edits: tuple[tuple[str, str], ...]) -> str:
    """Apply each (old, new) replacement exactly once, or raise.

    A pattern that no longer matches means the header changed; failing loudly
    keeps a stale mutant from silently testing nothing.
    """
    for old, new in edits:
        count = text.count(old)
        if count != 1:
            raise ValueError(f"expected exactly one match for {old.strip()!r}, found {count}")
        text = text.replace(old, new)
    return text


def outcome(output: str) -> str:
    """Classify GenMC's output as 'verified', 'vacuous', 'violation' or 'error'."""
    if "No errors were detected." in output:
        # A run in which every execution was blocked checks nothing, so it
        # must not count as a proof.
        if not executions(output):
            return "vacuous"
        return "verified"
    for line in output.splitlines():
        if line.startswith("Error:"):
            return "violation"
    return "error"


def first_error(output: str) -> str:
    for line in output.splitlines():
        if line.startswith("Error:"):
            return line.strip()
    lines = [l for l in output.splitlines() if l.strip()]
    return lines[-1].strip() if lines else ""


def executions(output: str) -> int | None:
    for line in output.splitlines():
        if line.startswith("Number of complete executions explored:"):
            return int(line.rsplit(":", 1)[1])
    return None


def prepare(tree: Path, mutant: Mutant | None) -> Path:
    include = tree / "include"
    shutil.copytree(ROOT / "include", include)
    header = include / HEADER
    edits = COMPAT_EDITS + (((mutant.old, mutant.new),) if mutant else ())
    header.write_text(apply_edits(header.read_text(encoding="utf-8"), edits), encoding="utf-8")
    return include


def run_genmc(genmc: str, model: str, include: Path, bound: tuple[int, int],
              timeout: int) -> dict:
    capacity, items = bound
    argv = [genmc, f"--{model}", "--disable-estimation", "--",
            "-std=c++20", f"-I{include}", f"-DCAPACITY={capacity}", f"-DITEMS={items}",
            str(HARNESS)]
    started = time.monotonic()
    try:
        proc = subprocess.run(argv, capture_output=True, text=True, timeout=timeout)
        output = proc.stdout + proc.stderr
    except subprocess.TimeoutExpired:
        output = "Error: timed out"
    return {"model": model, "capacity": capacity, "items": items,
            "outcome": outcome(output), "detail": first_error(output),
            "executions": executions(output),
            "seconds": round(time.monotonic() - started, 2)}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--genmc", default=os.environ.get("GENMC") or shutil.which("genmc"),
                        help="GenMC executable (default: $GENMC or genmc on PATH)")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--timeout", type=int, default=600, help="seconds per GenMC run")
    args = parser.parse_args(argv)
    if not args.genmc:
        print("GenMC not found. Pass --genmc or set GENMC.", file=sys.stderr)
        return 2
    version = subprocess.run([args.genmc, "--version"], capture_output=True, text=True)
    runs: list[dict] = []
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        shipped = prepare(Path(tmp) / "shipped", None)
        for bound in BOUNDS:
            for model in SHIPPED_MODELS:
                result = run_genmc(args.genmc, model, shipped, bound, args.timeout)
                result.update(variant="shipped", expect="verified")
                runs.append(result)
        for mutant in MUTANTS:
            include = prepare(Path(tmp) / mutant.name, mutant)
            for model in MUTANT_MODELS:
                result = run_genmc(args.genmc, model, include, MUTANT_BOUND, args.timeout)
                result.update(variant=mutant.name, weakens=mutant.weakens, expect="violation")
                runs.append(result)
    print(f"{'variant':<18} {'model':<5} {'bound':<6} {'expect':<9} {'got':<9} {'execs':>6}  detail")
    for r in runs:
        r["as_expected"] = r["outcome"] == r["expect"]
        ok = ok and r["as_expected"]
        mark = "" if r["as_expected"] else "   <-- UNEXPECTED"
        print(f"{r['variant']:<18} {r['model']:<5} {r['capacity']}/{r['items']:<4} "
              f"{r['expect']:<9} {r['outcome']:<9} {str(r['executions'] or '-'):>6}  "
              f"{r['detail'] if r['outcome'] != 'verified' else ''}{mark}")
    args.out.mkdir(parents=True, exist_ok=True)
    report = {"tool": "tools/model_check.py",
              "genmc": (version.stdout + version.stderr).strip().splitlines()[:2],
              "harness": str(HARNESS.relative_to(ROOT)), "ok": ok, "runs": runs}
    (args.out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("PROVED" if ok else "NOT PROVED", f"({sum(r['as_expected'] for r in runs)}/{len(runs)} as expected)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
