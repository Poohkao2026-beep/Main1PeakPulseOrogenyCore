#!/usr/bin/env python3
"""One command that proves PeakPulse still works, and that its tests can tell.

    python3 tools/verify.py doctor            # is this machine able to verify?
    python3 tools/verify.py list              # what each check proves
    python3 tools/verify.py run tsan mutation # run some checks
    python3 tools/verify.py run --all --json  # everything, machine-readable

Every run writes build/verify/report.json: the commit, the toolchain, and for
each check its outcome, duration, log path and the log's SHA-256. CI runs the
same commands, so a green local run and a green CI run mean the same thing.

Standard library only. Exit status is 0 only when every check ends as expected.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime as _dt
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import time
from pathlib import Path

SCHEMA_VERSION = 1
ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT = ROOT / "build" / "verify"

SANITIZER_ENV = {
    "ASAN_OPTIONS": "detect_leaks=1:abort_on_error=1:strict_string_checks=1",
    "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1",
    "TSAN_OPTIONS": "halt_on_error=1:second_deadlock_stack=1",
}


# Variables that load code into every process this script starts. A library
# preloaded this way could replace malloc, the clock or the thread functions
# under every test and benchmark, so verify refuses to run with one set.
INJECTION_VARIABLES = ("LD_PRELOAD", "LD_AUDIT", "DYLD_INSERT_LIBRARIES")


def injected(environ: dict[str, str]) -> list[str]:
    """The code-injection variables that are set, and not empty, in environ."""
    return [name for name in INJECTION_VARIABLES if environ.get(name)]


def sanitizer_env(system: str | None = None) -> dict[str, str]:
    """SANITIZER_ENV, adjusted for the host platform.

    Apple's ThreadSanitizer runtime ignores memory accesses made inside its
    interceptors by default (ignore_interceptors_accesses), and payload copies
    such as memcpy go through them. With that default, the race the mutation
    check plants went unreported on macOS arm64. Turning the flag off matches
    the Linux runtime.
    """
    env = dict(SANITIZER_ENV)
    if (system or platform.system()) == "Darwin":
        env["TSAN_OPTIONS"] += ":ignore_interceptors_accesses=0"
    return env

# The test that pins the release ordering. If the mutant survives it, the
# suite no longer guards the property the queue depends on.
MUTATION_SENTINEL_TEST = "RingBufferTests.PublishesSlotDataWithReleaseOrdering"
# The same role for the SPSC queue, whose tests live in their own CMake project.
SPSC_SENTINEL_TEST = "peak_pulse_spsc_contract"
TSAN_RACE_MARKER = "ThreadSanitizer: data race"


@dataclasses.dataclass(frozen=True)
class Check:
    name: str
    proves: str
    does_not_prove: str
    expect: str  # "pass", or "killed" for a mutant that the tests must catch
    configure: tuple[str, ...]
    ctest: bool = True
    extra_steps: tuple[tuple[str, ...], ...] = ()
    source: str = "."  # CMake source directory, relative to the repository root
    sentinel: str = MUTATION_SENTINEL_TEST  # must fail for a mutant to count as killed


def _configure(*cache: str) -> tuple[str, ...]:
    return tuple(f"-D{c}" for c in cache)


CHECKS: tuple[Check, ...] = (
    Check(
        name="release",
        proves="Release build with warnings as errors, every unit and stress "
        "test, the capacity-one compile failure and the perf smoke run.",
        does_not_prove="Absence of data races or memory errors; any timing claim.",
        expect="pass",
        configure=_configure("CMAKE_BUILD_TYPE=Release", "PEAK_PULSE_BUILD_BENCHMARKS=ON"),
    ),
    Check(
        name="asan-ubsan",
        proves="No out-of-bounds access, use-after-free, leak or undefined "
        "behaviour on any path the tests reach.",
        does_not_prove="Paths the tests never execute.",
        expect="pass",
        configure=_configure(
            "CMAKE_BUILD_TYPE=Debug",
            "PEAK_PULSE_ENABLE_ASAN=ON",
            "PEAK_PULSE_ENABLE_UBSAN=ON",
            "PEAK_PULSE_BUILD_BENCHMARKS=OFF",
        ),
    ),
    Check(
        name="tsan",
        proves="No data race in the interleavings the MPMC unit and 4x4 "
        "stress tests produce under ThreadSanitizer.",
        does_not_prove="Every possible interleaving; TSan is dynamic, not a model checker.",
        expect="pass",
        configure=_configure(
            "CMAKE_BUILD_TYPE=Debug",
            "PEAK_PULSE_ENABLE_TSAN=ON",
            "PEAK_PULSE_BUILD_BENCHMARKS=OFF",
        ),
    ),
    Check(
        name="mutation",
        proves="The tests notice when slot publication is weakened from "
        "release to relaxed: the TSan suite must fail with a data race, and "
        f"{MUTATION_SENTINEL_TEST} must be among the failures.",
        does_not_prove="That every other memory order is load-bearing.",
        expect="killed",
        configure=_configure(
            "CMAKE_BUILD_TYPE=Debug",
            "PEAK_PULSE_ENABLE_TSAN=ON",
            "PEAK_PULSE_MUTATE_WEAKEN_ORDER=ON",
            "PEAK_PULSE_BUILD_BENCHMARKS=OFF",
        ),
    ),
    Check(
        name="spsc-tsan",
        proves="No data race in the SPSC contract tests (wrap-around, paused "
        "peers, 2.05 million threaded hand-offs) or the MPMC progress contract "
        "under ThreadSanitizer.",
        does_not_prove="Every possible interleaving; TSan is dynamic, not a model checker.",
        expect="pass",
        source="tests/progress_contract",
        configure=_configure(
            "CMAKE_BUILD_TYPE=Debug",
            "CMAKE_CXX_FLAGS=-fsanitize=thread -O1 -fno-omit-frame-pointer",
            "CMAKE_EXE_LINKER_FLAGS=-fsanitize=thread",
        ),
    ),
    Check(
        name="spsc-mutation",
        proves="The SPSC tests notice when the producer publishes its write "
        "index without release: they must fail with a ThreadSanitizer data "
        f"race, and {SPSC_SENTINEL_TEST} must be among the failures.",
        does_not_prove="That the consumer's release of its read index is "
        "load-bearing under these tests.",
        expect="killed",
        source="tests/progress_contract",
        sentinel=SPSC_SENTINEL_TEST,
        configure=_configure(
            "CMAKE_BUILD_TYPE=Debug",
            "CMAKE_CXX_FLAGS=-fsanitize=thread -O1 -fno-omit-frame-pointer "
            "-DPEAK_PULSE_SPSC_MUTATE_WEAKEN_ORDER",
            "CMAKE_EXE_LINKER_FLAGS=-fsanitize=thread",
        ),
    ),
)
CHECK_NAMES = tuple(c.name for c in CHECKS)


# --------------------------------------------------------------------------
# Judging outcomes. Kept pure so tools/test_verify.py can test it directly.


def sentinel_failed(log_text: str, sentinel: str) -> bool:
    """True when ctest listed the sentinel test among its failures.

    ctest prints every test's name, passing or not, so the name alone in the
    log is not evidence. It has to appear in the "The following tests FAILED:"
    list, as "  N - name (reason)". The reason varies by platform: Linux TSan
    exits non-zero ("Failed"), Apple's aborts ("Subprocess aborted").
    """
    in_failures = False
    for line in log_text.splitlines():
        if "The following tests FAILED:" in line:
            in_failures = True
            continue
        if in_failures:
            name = line.strip().partition(" - ")[2].partition(" (")[0]
            if name == sentinel:
                return True
            if not line.strip():
                in_failures = False
    return False


def judge(expect: str, configure_ok: bool, build_ok: bool, test_exit: int | None,
          log_text: str, sentinel: str = MUTATION_SENTINEL_TEST) -> tuple[str, str]:
    """Return (status, reason) where status is 'passed' or 'failed'.

    A mutant only counts as killed when it compiled and the tests then failed
    for the right reason. A broken build is never a kill.
    """
    if not configure_ok:
        return "failed", "CMake configure failed; see the log."
    if not build_ok:
        return "failed", "Build failed; see the log."
    if expect == "pass":
        if test_exit == 0:
            return "passed", "All tests passed."
        return "failed", f"ctest exited {test_exit}."
    if expect == "killed":
        if test_exit == 0:
            return "failed", ("Mutant survived: the weakened ordering passed every test. "
                              "The suite no longer guards publication ordering.")
        if TSAN_RACE_MARKER not in log_text:
            return "failed", ("Tests failed, but not with a ThreadSanitizer data race. "
                              "The failure is unrelated to the mutation; read the log.")
        if not sentinel_failed(log_text, sentinel):
            return "failed", (f"{sentinel} did not fail. The kill came "
                              "from elsewhere; the dedicated ordering test is weak.")
        return "passed", "Mutant killed by a ThreadSanitizer data race."
    raise ValueError(f"unknown expectation {expect!r}")


# --------------------------------------------------------------------------
# Toolchain discovery


def _version(cmd: list[str]) -> str | None:
    exe = shutil.which(cmd[0])
    if not exe:
        return None
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.TimeoutExpired):
        return None
    first = (out.stdout or out.stderr).strip().splitlines()
    return first[0] if first else exe


def _git(*args: str) -> str | None:
    try:
        out = subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return out.stdout.strip() if out.returncode == 0 else None


def probe_sanitizer(compiler: str, flag: str) -> bool:
    """Compile and link a trivial program with a sanitizer flag."""
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "probe.cpp"
        src.write_text("int main() { return 0; }\n", encoding="utf-8")
        try:
            out = subprocess.run([compiler, flag, str(src), "-o", str(Path(tmp) / "probe")],
                                 capture_output=True, timeout=60)
        except (OSError, subprocess.TimeoutExpired):
            return False
        return out.returncode == 0


def doctor(cxx: str | None) -> dict:
    compiler = cxx or os.environ.get("CXX") or "c++"
    tools = {
        "cmake": _version(["cmake", "--version"]),
        "ninja": _version(["ninja", "--version"]),
        "ctest": _version(["ctest", "--version"]),
        "cxx": _version([compiler, "--version"]),
        "git": _version(["git", "--version"]),
    }
    problems: list[str] = []
    if not tools["cmake"]:
        problems.append("cmake not found. Install CMake 3.25 or newer and put it on PATH.")
    if not tools["ctest"]:
        problems.append("ctest not found. It ships with CMake; check your PATH.")
    if not tools["cxx"]:
        problems.append(f"C++ compiler {compiler!r} not found. Pass --cxx g++ or --cxx clang++.")
    for name in injected(dict(os.environ)):
        problems.append(f"{name} is set. verify refuses to run with it; unset it first.")
    sanitizers = {}
    if tools["cxx"] and platform.system() != "Windows":
        for name, flag in (("thread", "-fsanitize=thread"),
                           ("address,undefined", "-fsanitize=address,undefined")):
            sanitizers[name] = probe_sanitizer(compiler, flag)
            if not sanitizers[name]:
                problems.append(
                    f"{compiler} cannot link {flag}. Install the sanitizer runtime "
                    "(Ubuntu clang: `sudo apt-get install libclang-rt-18-dev`, matching your "
                    "clang version), or use --cxx g++. The asan-ubsan, tsan and mutation "
                    "checks need it.")
    rnd = Path("/proc/sys/vm/mmap_rnd_bits")
    if rnd.exists():
        try:
            bits = int(rnd.read_text().strip())
        except (OSError, ValueError):
            # Root-only on some kernels (GitHub's runners among them).
            bits = None
        if bits is not None and bits > 28:
            problems.append(
                f"vm.mmap_rnd_bits is {bits}; older ThreadSanitizer runtimes crash above 28. "
                "Run `sudo sysctl vm.mmap_rnd_bits=28` before the tsan and mutation checks.")
    return {"ok": not problems, "tools": tools, "sanitizers": sanitizers, "problems": problems,
            "platform": platform.platform(), "python": platform.python_version()}


# --------------------------------------------------------------------------
# Running


def plan(check: Check, out: Path, cxx: str | None, jobs: int) -> list[list[str]]:
    build_dir = out / check.name
    # --fresh rebuilds the cache on every run. Without it, a run with another
    # --cxx than the last one makes CMake delete the cache because the compiler
    # changed, and the -D values on that same command line are lost: the
    # sanitizer and mutation flags vanish, sanitizer checks pass on an
    # uninstrumented build, and mutants survive.
    configure = ["cmake", "--fresh", "-S", str(ROOT / check.source), "-B", str(build_dir),
                 *check.configure]
    if shutil.which("ninja"):
        configure += ["-G", "Ninja"]
    if cxx:
        configure.append(f"-DCMAKE_CXX_COMPILER={cxx}")
    steps = [configure, ["cmake", "--build", str(build_dir), "--parallel", str(jobs)]]
    if check.ctest:
        steps.append(["ctest", "--test-dir", str(build_dir), "--output-on-failure",
                      "--no-tests=error", "--parallel", str(max(1, jobs // 2))])
    steps += [list(s) for s in check.extra_steps]
    return steps


def run_check(check: Check, out: Path, cxx: str | None, jobs: int) -> dict:
    out.mkdir(parents=True, exist_ok=True)
    log_path = out / f"{check.name}.log"
    env = {**os.environ, **sanitizer_env()}
    started = time.monotonic()
    results: list[int | None] = []
    with log_path.open("w", encoding="utf-8") as log:
        for argv in plan(check, out, cxx, jobs):
            log.write(f"$ {' '.join(argv)}\n")
            log.flush()
            proc = subprocess.run(argv, cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT)
            results.append(proc.returncode)
            # Configure and build failures end the check; a failing ctest is data.
            if proc.returncode != 0 and len(results) < 3:
                break
    text = log_path.read_text(encoding="utf-8", errors="replace")
    configure_ok = len(results) >= 1 and results[0] == 0
    build_ok = len(results) >= 2 and results[1] == 0
    test_exit = results[2] if len(results) >= 3 else None
    status, reason = judge(check.expect, configure_ok, build_ok, test_exit, text,
                           sentinel=check.sentinel)
    return {
        "name": check.name,
        "expect": check.expect,
        "status": status,
        "reason": reason,
        "exit_codes": results,
        "seconds": round(time.monotonic() - started, 2),
        "log": str(log_path.relative_to(ROOT)) if log_path.is_relative_to(ROOT) else str(log_path),
        "log_sha256": hashlib.sha256(log_path.read_bytes()).hexdigest(),
    }


def select(names: list[str], everything: bool) -> list[Check]:
    if everything:
        return list(CHECKS)
    if not names:
        raise SystemExit("Name at least one check, or pass --all. See `verify.py list`.")
    unknown = [n for n in names if n not in CHECK_NAMES]
    if unknown:
        raise SystemExit(f"Unknown check(s): {', '.join(unknown)}. "
                         f"Choose from: {', '.join(CHECK_NAMES)}.")
    by_name = {c.name: c for c in CHECKS}
    return [by_name[n] for n in dict.fromkeys(names)]


def report_header(cxx: str | None) -> dict:
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "tools/verify.py",
        "commit": _git("rev-parse", "HEAD"),
        "dirty": bool(_git("status", "--porcelain")),
        "started_at": _dt.datetime.now(_dt.timezone.utc).isoformat(timespec="seconds"),
        "doctor": doctor(cxx),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="verify.py", description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    p_doc = sub.add_parser("doctor", help="check the toolchain this machine has")
    p_doc.add_argument("--cxx", help="C++ compiler to check (default: $CXX or c++)")
    p_doc.add_argument("--json", action="store_true")

    p_list = sub.add_parser("list", help="show every check and what it proves")
    p_list.add_argument("--json", action="store_true")

    p_run = sub.add_parser("run", help="run checks and write build/verify/report.json")
    p_run.add_argument("checks", nargs="*", metavar="CHECK", help=", ".join(CHECK_NAMES))
    p_run.add_argument("--all", action="store_true", help="run every check")
    p_run.add_argument("--cxx", help="C++ compiler, e.g. g++ or clang++")
    p_run.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    p_run.add_argument("--out", type=Path, default=DEFAULT_OUT, help="build and report directory")
    p_run.add_argument("--dry-run", action="store_true", help="print the commands, run nothing")
    p_run.add_argument("--keep-going", action="store_true", help="run later checks after a failure")
    p_run.add_argument("--json", action="store_true", help="print the report as JSON")

    args = parser.parse_args(argv)

    if args.command == "doctor":
        result = doctor(args.cxx)
        if args.json:
            print(json.dumps(result, indent=2))
        else:
            for tool, version in result["tools"].items():
                print(f"{tool:6} {version or 'MISSING'}")
            for problem in result["problems"]:
                print(f"problem: {problem}")
            print("ready" if result["ok"] else "not ready")
        return 0 if result["ok"] else 1

    if args.command == "list":
        rows = [dataclasses.asdict(c) for c in CHECKS]
        if args.json:
            print(json.dumps([{k: r[k] for k in ("name", "expect", "proves", "does_not_prove")}
                              for r in rows], indent=2))
        else:
            for c in CHECKS:
                print(f"{c.name}\n  proves:        {c.proves}\n  does not prove: {c.does_not_prove}")
        return 0

    checks = select(args.checks, args.all)
    out = args.out.resolve()
    if not args.dry_run and (names := injected(dict(os.environ))):
        print(f"refusing to run: {', '.join(names)} would load code into every check. "
              "Unset it and run again.", file=sys.stderr)
        return 2
    if args.dry_run:
        dry = {c.name: [" ".join(s) for s in plan(c, out, args.cxx, args.jobs)] for c in checks}
        print(json.dumps(dry, indent=2) if args.json else
              "\n".join(f"[{n}]\n  " + "\n  ".join(s) for n, s in dry.items()))
        return 0

    report = report_header(args.cxx)
    report["checks"] = []
    for check in checks:
        if not args.json:
            print(f"[{check.name}] running...", flush=True)
        result = run_check(check, out, args.cxx, args.jobs)
        report["checks"].append(result)
        if not args.json:
            print(f"[{check.name}] {result['status']} in {result['seconds']}s: {result['reason']}")
        if result["status"] != "passed" and not args.keep_going:
            break
    ran = {r["name"] for r in report["checks"]}
    report["skipped"] = [c.name for c in checks if c.name not in ran]
    report["ok"] = not report["skipped"] and all(r["status"] == "passed" for r in report["checks"])
    out.mkdir(parents=True, exist_ok=True)
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(f"report: {out / 'report.json'}")
        print("VERIFIED" if report["ok"] else "NOT VERIFIED")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
