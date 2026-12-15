#!/usr/bin/env python3
"""Check that the queues' hot paths compile to the minimum ordering needed.

    python3 tools/codegen_check.py            # compile and check
    python3 tools/codegen_check.py --self-test  # also prove the check can fail

tests/codegen/hot_paths.cpp wraps each push and pop in a plain function. This
script compiles it to assembly for x86-64 and ARM64 with every compiler it
finds, then counts the ordering instructions in each function:

  x86-64 is TSO: loads already acquire and stores already release, so an
  acquire/release queue needs no fence at all. Any mfence, xchg or locked
  instruction in an SPSC call means an order is stronger than it needs to be.
  MPMC needs exactly one locked compare-and-swap per call (the slot claim).

  ARM64 is weakly ordered, so each acquire and release costs an instruction.
  An SPSC call needs exactly one acquire load (ldar or ldapr) of the other
  side's index and one release store (stlr) of its own, and no dmb barrier.
  An MPMC call needs one acquire load and one release store of the slot's
  sequence, one compare-and-swap with no ordering of its own (cas, or the
  library call __aarch64_cas8_relax), and no dmb.

  SpinBackoff::pause must be one spin-wait hint: pause on x86-64, yield on
  ARM64, and no fence.

Counts are of instructions in the code, not executed per call: a load inside
a retry loop counts once. Assembly is kept in build/codegen/ for reading, and
the results go to build/codegen/report.json.

No hot path may call out: a call or tail call is where an allocation, a lock
or a system call would show. The one exception is GCC's ARM64 helper for the
relaxed compare-and-swap.

--self-test edits a copy of the headers in four ways and checks that each
edit is caught: a seq_cst publish (caught on x86-64, where it becomes xchg),
a relaxed publish (caught on ARM64, where the stlr disappears), a function
call inside SPSC push (caught on x86-64) and a spin wait without ARM's yield
hint (caught on ARM64).

Standard library only.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "tests" / "codegen" / "hot_paths.cpp"
DEFAULT_OUT = ROOT / "build" / "codegen"
FUNCTIONS = ("pp_spsc_push", "pp_spsc_pop", "pp_mpmc_push", "pp_mpmc_pop", "pp_spin_pause")
FLAGS = ("-std=c++20", "-O2", "-S", "-fno-asynchronous-unwind-tables")


def find_compilers() -> list[dict]:
    """Every (compiler, target) pair that is installed here."""
    found = []
    clang = shutil.which("clang++")
    if clang:
        for target in ("x86_64-linux-gnu", "aarch64-linux-gnu"):
            found.append({"name": f"clang-{target.split('-')[0]}", "arch": target.split("-")[0],
                          "argv": [clang, f"--target={target}"]})
    for cxx, arch in (("g++", "x86_64"), ("aarch64-linux-gnu-g++", "aarch64")):
        path = shutil.which(cxx)
        if path and (arch == "aarch64" or subprocess.run(
                [path, "-dumpmachine"], capture_output=True, text=True).stdout.startswith("x86_64")):
            found.append({"name": f"gcc-{arch}", "arch": arch, "argv": [path]})
    return found


def functions(asm: str) -> dict[str, list[str]]:
    """Split assembly into {function: [instruction lines]} for FUNCTIONS."""
    bodies: dict[str, list[str]] = {}
    current = None
    for line in asm.splitlines():
        label = re.match(r"^([A-Za-z_][\w.$]*):", line)
        if label:
            name = label.group(1)
            if name in FUNCTIONS:
                current = name
                bodies[current] = []
            elif not name.startswith("."):
                current = None
            continue
        if current and re.match(r"^\s+\.size\s", line):
            current = None
            continue
        if current:
            text = line.split("//")[0].split("#")[0].strip()
            if text and not text.startswith("."):
                bodies[current].append(text)
    return bodies


def count(body: list[str], pattern: str) -> int:
    regex = re.compile(pattern)
    return sum(1 for ins in body if regex.match(ins))


X86_LOCKED = r"lock\b"
X86_FENCE = r"(mfence|xchg\w*)\b"
ARM_ACQ_LOAD = r"(ldar|ldapr)\s"
ARM_REL_STORE = r"stlr\s"
ARM_BARRIER = r"dmb\b"
ARM_RELAXED_CAS = r"(cas\s|bl\s+__aarch64_cas\d+_relax\b)"
X86_PAUSE = r"(pause|rep nop)\b"  # GCC spells pause as rep nop, the same bytes
ARM_YIELD = r"yield\b"
# Any call or tail call out of a hot path: an allocation, a lock, a syscall or
# any library function. Local branches go to .L labels, so they do not match.
X86_CALL = r"(call\w*\s|jmp\s+[A-Za-z_])"
ARM_CALL = r"(bl\s+(?!__aarch64_cas\d+_relax\b)|b\s+[A-Za-z_])"
ARM_ORDERED_RMW = r"(casa|casl|casal|ldaxr|stlxr|swpa|swpl|ldadda|ldaddl)\w*\s|bl\s+__aarch64_\w+_(acq|rel|acq_rel)\b"


def expectations(arch: str, function: str) -> list[tuple[str, str, int]]:
    """(description, pattern, exact count) rules for one function."""
    if function == "pp_spin_pause":
        # The spin-wait hint, not a fence: x86 pause, ARM yield.
        if arch == "x86_64":
            return [("pause hints", X86_PAUSE, 1), ("mfence or xchg", X86_FENCE, 0),
                    ("calls", X86_CALL, 0)]
        return [("yield hints", ARM_YIELD, 1), ("dmb barriers", ARM_BARRIER, 0),
                ("calls", ARM_CALL, 0)]
    spsc = "spsc" in function
    if arch == "x86_64":
        return [("locked instructions", X86_LOCKED, 0 if spsc else 1),
                ("mfence or xchg", X86_FENCE, 0),
                ("calls", X86_CALL, 0)]
    rules = [("calls other than the relaxed compare-and-swap helper", ARM_CALL, 0),
             ("acquire loads", ARM_ACQ_LOAD, 1),
             ("release stores", ARM_REL_STORE, 1),
             ("dmb barriers", ARM_BARRIER, 0),
             ("ordered read-modify-writes", ARM_ORDERED_RMW, 0)]
    if not spsc:
        rules.append(("relaxed compare-and-swaps", ARM_RELAXED_CAS, 1))
    return rules


def check(compiler: dict, include: Path, out: Path) -> list[dict]:
    out.mkdir(parents=True, exist_ok=True)
    asm_path = out / f"{compiler['name']}.s"
    proc = subprocess.run(compiler["argv"] + list(FLAGS) + [f"-I{include}", "-o", str(asm_path),
                                                            str(SOURCE)],
                          capture_output=True, text=True)
    if proc.returncode != 0:
        return [{"compiler": compiler["name"], "function": "*", "rule": "compiles",
                 "expected": 0, "found": proc.returncode, "ok": False,
                 "detail": proc.stderr.strip().splitlines()[-1:]}]
    bodies = functions(asm_path.read_text(encoding="utf-8"))
    results = []
    for function in FUNCTIONS:
        body = bodies.get(function)
        if body is None:
            results.append({"compiler": compiler["name"], "function": function, "rule": "present",
                            "expected": 1, "found": 0, "ok": False})
            continue
        for description, pattern, expected in expectations(compiler["arch"], function):
            found = count(body, pattern)
            results.append({"compiler": compiler["name"], "function": function,
                            "rule": description, "expected": expected, "found": found,
                            "ok": found == expected})
    return results


SELF_TEST_MUTANTS = (
    ("seq_cst publish", "x86_64", "spsc_ring_buffer.hpp",
     "static constexpr auto publish_order = std::memory_order_release;",
     "static constexpr auto publish_order = std::memory_order_seq_cst;"),
    ("relaxed publish", "aarch64", "spsc_ring_buffer.hpp",
     "static constexpr auto publish_order = std::memory_order_release;",
     "static constexpr auto publish_order = std::memory_order_relaxed;"),
    # A function call inside push stands for an allocation, a lock or any
    # other library call creeping into the hot path.
    ("call in SPSC push", "x86_64", "spsc_ring_buffer.hpp",
     "slots_[write].emplace(value);",
     "slots_[write].emplace(value); { void pp_codegen_probe() noexcept; pp_codegen_probe(); }"),
    ("no ARM spin hint", "aarch64", "ring_buffer.hpp",
     '__asm__ __volatile__("yield" ::: "memory");',
     "std::atomic_signal_fence(std::memory_order_relaxed);"),
)


def self_test(compilers: list[dict], out: Path) -> list[dict]:
    """Each mutant must make the check fail on its architecture."""
    outcomes = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, arch, header_name, old, new in SELF_TEST_MUTANTS:
            include = Path(tmp) / name.replace(" ", "-") / "include"
            shutil.copytree(ROOT / "include", include)
            header = include / "peak_pulse" / header_name
            text = header.read_text(encoding="utf-8")
            if text.count(old) != 1:
                raise ValueError(f"self-test mutant {name!r}: pattern not found once in the header")
            header.write_text(text.replace(old, new), encoding="utf-8")
            for compiler in (c for c in compilers if c["arch"] == arch):
                results = check(compiler, include, out / "self-test" / name.replace(" ", "-"))
                caught = any(not r["ok"] for r in results)
                outcomes.append({"mutant": name, "compiler": compiler["name"], "caught": caught})
    return outcomes


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--require", nargs="*", default=[],
                        help="compiler names that must be present, e.g. clang-x86_64 gcc-aarch64")
    args = parser.parse_args(argv)
    compilers = find_compilers()
    missing = [name for name in args.require if name not in {c["name"] for c in compilers}]
    if missing or not compilers:
        print(f"missing compilers: {missing or 'all'}", file=sys.stderr)
        return 2
    results = [r for c in compilers for r in check(c, ROOT / "include", args.out)]
    for r in results:
        mark = "ok " if r["ok"] else "BAD"
        print(f"{mark} {r['compiler']:<14} {r['function']:<13} {r['rule']:<27} "
              f"expected {r['expected']}, found {r['found']}")
    ok = all(r["ok"] for r in results)
    report = {"tool": "tools/codegen_check.py", "ok": ok,
              "compilers": [c["name"] for c in compilers], "results": results}
    if args.self_test:
        outcomes = self_test(compilers, args.out)
        for o in outcomes:
            print(f"{'ok ' if o['caught'] else 'BAD'} self-test: {o['mutant']} "
                  f"{'caught' if o['caught'] else 'NOT caught'} by {o['compiler']}")
        report["self_test"] = outcomes
        ok = ok and bool(outcomes) and all(o["caught"] for o in outcomes)
        report["ok"] = ok
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("MINIMAL" if ok else "NOT MINIMAL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
