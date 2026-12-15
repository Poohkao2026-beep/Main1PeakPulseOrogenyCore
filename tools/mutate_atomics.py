#!/usr/bin/env python3
"""Weaken every acquire, release, acq_rel and seq_cst in the queues, one at a time.

For each memory order in include/peak_pulse/ring_buffer.hpp and
spsc_ring_buffer.hpp, this copies the working tree, replaces that one order
with memory_order_relaxed, builds the test suites under ThreadSanitizer and
runs them. A mutant is killed when the tests fail. Any mutant that survives
fails the run, because it means either the order is not needed or no test
reaches it; both need a person to look.

    python3 tools/mutate_atomics.py --list     # show the sites, build nothing
    python3 tools/mutate_atomics.py            # about 3 minutes on 4 cores

The unmutated tree is built and run first; if it fails, nothing is judged.
This tool reads the queue headers and never edits them in place.
"""

from __future__ import annotations

import argparse
import dataclasses
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from verify import injected, sanitizer_env  # noqa: E402

HEADERS = ("include/peak_pulse/ring_buffer.hpp", "include/peak_pulse/spsc_ring_buffer.hpp")
ORDER = re.compile(r"std::memory_order_(acquire|release|acq_rel|seq_cst)\b")
MUTANT_GUARD = re.compile(r"#\s*if\s+defined\(\s*PEAK_PULSE\w*MUTATE\w*\s*\)")


@dataclasses.dataclass(frozen=True)
class Site:
    header: str
    line: int      # 1-based
    column: int    # 0-based offset of the match in the line
    order: str
    text: str

    @property
    def name(self) -> str:
        return f"{Path(self.header).name}:{self.line} {self.order}->relaxed"


def find_sites(header: str, text: str) -> list[Site]:
    """Every strong memory order outside comments and outside the built-in mutant branches."""
    sites: list[Site] = []
    in_mutant_branch = False
    for number, line in enumerate(text.splitlines(), start=1):
        stripped = line.strip()
        if MUTANT_GUARD.match(stripped):
            in_mutant_branch = True
            continue
        if in_mutant_branch and stripped.startswith(("#else", "#endif")):
            in_mutant_branch = False
            continue
        if in_mutant_branch or stripped.startswith("//"):
            continue
        code = line.split("//", 1)[0]
        for match in ORDER.finditer(code):
            sites.append(Site(header, number, match.start(), match.group(1), stripped))
    return sites


def mutate(text: str, site: Site) -> str:
    lines = text.splitlines(keepends=True)
    line = lines[site.line - 1]
    old = f"std::memory_order_{site.order}"
    if line[site.column:site.column + len(old)] != old:
        raise ValueError(f"{site.name}: the header changed since the sites were found")
    lines[site.line - 1] = line[:site.column] + "std::memory_order_relaxed" + line[site.column + len(old):]
    return "".join(lines)


def copy_tree(dest: Path) -> None:
    files = subprocess.run(
        ["git", "ls-files", "-co", "--exclude-standard", "-z"],
        cwd=ROOT, check=True, capture_output=True,
    ).stdout.decode().split("\0")
    for rel in filter(None, files):
        if rel.startswith("build/"):
            continue
        src = ROOT / rel
        if src.is_file():
            target = dest / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, target)


def build_and_test(tree: Path, cxx: str, jobs: int, log: Path) -> tuple[bool, bool, str]:
    """Returns (built, tests_passed, failing tests)."""
    env = {**os.environ, **sanitizer_env()}
    env["TSAN_OPTIONS"] = env.get("TSAN_OPTIONS", "") + " halt_on_error=1"
    tsan = "-fsanitize=thread -O1 -fno-omit-frame-pointer"
    steps = [
        ["cmake", "-S", str(tree), "-B", str(tree / "b-main"), "-G", "Ninja",
         "-DCMAKE_BUILD_TYPE=Debug", f"-DCMAKE_CXX_COMPILER={cxx}",
         "-DPEAK_PULSE_ENABLE_TSAN=ON", "-DPEAK_PULSE_BUILD_BENCHMARKS=OFF"],
        ["cmake", "--build", str(tree / "b-main"), "-j", str(jobs)],
        ["cmake", "-S", str(tree / "tests/progress_contract"), "-B", str(tree / "b-contract"),
         "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Debug", f"-DCMAKE_CXX_COMPILER={cxx}",
         f"-DCMAKE_CXX_FLAGS={tsan}", "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread"],
        ["cmake", "--build", str(tree / "b-contract"), "-j", str(jobs)],
    ]
    with log.open("w") as out:
        for step in steps:
            if subprocess.run(step, stdout=out, stderr=subprocess.STDOUT, env=env).returncode:
                return False, False, ""
        failed: list[str] = []
        for build in ("b-main", "b-contract"):
            result = subprocess.run(
                ["ctest", "--test-dir", str(tree / build), "-j", str(jobs), "--output-on-failure"],
                capture_output=True, text=True, env=env,
            )
            out.write(result.stdout + result.stderr)
            failed += re.findall(r"^\s*\d+ - (\S+) \(", result.stdout, re.MULTILINE)
    return True, not failed, ", ".join(failed)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--list", action="store_true", help="print the sites and exit")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--out", type=Path, default=ROOT / "build" / "mutate")
    args = parser.parse_args(argv)

    sites = [s for h in HEADERS for s in find_sites(h, (ROOT / h).read_text())]
    if args.list:
        for site in sites:
            print(f"{site.name:45} {site.text}")
        return 0
    if not sites:
        print("FAIL: found no memory orders to mutate; the headers moved or the pattern is stale")
        return 1
    found = injected(os.environ)
    if found:
        print(f"refusing to run with {', '.join(found)} set")
        return 2

    args.out.mkdir(parents=True, exist_ok=True)
    rows: list[dict] = []

    def run(label: str, site: Site | None) -> tuple[bool, bool, str, float]:
        start = time.monotonic()
        with tempfile.TemporaryDirectory(prefix="pp-mutant-") as tmp:
            tree = Path(tmp)
            copy_tree(tree)
            if site is not None:
                path = tree / site.header
                path.write_text(mutate(path.read_text(), site))
            log = args.out / f"{label}.log"
            built, passed, failed = build_and_test(tree, args.cxx, args.jobs, log)
        return built, passed, failed, time.monotonic() - start

    built, passed, failed, secs = run("baseline", None)
    if not (built and passed):
        print(f"FAIL: the unmutated tree {'did not build' if not built else 'fails: ' + failed}; "
              f"see {args.out / 'baseline.log'}")
        return 1
    print(f"baseline passes ({secs:.0f}s)")

    survivors = 0
    for index, site in enumerate(sites):
        built, passed, failed, secs = run(f"mutant-{index:02d}", site)
        if not built:
            verdict = "error"
        elif passed:
            verdict = "SURVIVED"
            survivors += 1
        else:
            verdict = "killed"
        rows.append({**dataclasses.asdict(site), "verdict": verdict, "failing_tests": failed,
                     "seconds": round(secs, 1)})
        print(f"{verdict:8} {site.name:45} {failed}")

    errors = sum(r["verdict"] == "error" for r in rows)
    killed = len(rows) - survivors - errors
    report = {"cxx": args.cxx, "mutants": len(rows), "killed": killed, "survived": survivors,
              "errors": errors, "results": rows}
    (args.out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{killed} of {len(rows)} mutants killed; report: {args.out / 'report.json'}")
    if survivors or errors:
        print("FAIL: every weakened order must make a test fail. A survivor means the order is "
              "unneeded or untested; add a test (Verifier) or remove the order (Builder), never both.")
        return 1
    print("ALL MUTANTS KILLED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
