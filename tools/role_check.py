#!/usr/bin/env python3
"""Check that each commit in a range kept to its role.

    python3 tools/role_check.py --base origin/main --head HEAD

The Claude Duet workflow splits work between a Builder, who changes the
queues, and a Verifier, who changes the checks that judge them. A Builder who
can also edit the tests or the measuring tool can make any change pass, so
this script reads the commit subjects and refuses three things:

  - a commit whose subject starts "Builder:" that changes a verification
    path (tests/, tools/, benchmarks/latency/, .github/workflows/);
  - a commit whose subject starts "Verifier:" that changes the queue code
    (include/);
  - any commit written with an AI agent (a "Co-Authored-By: Claude" trailer)
    that changes a path reserved for the owner, listed in RESERVED below.

It also lists every verification path the range changes, whoever changed it,
so a reviewer sees at a glance when the judge moved along with the code.

Subjects can be mislabelled, so this is a tripwire, not a proof: the list of
changed verification paths is what to read in review. Standard library only.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

VERIFICATION_PATHS = ("tests/", "tools/", "benchmarks/latency/", ".github/workflows/")
CODE_PATHS = ("include/",)

# Paths no AI-written commit may change, with the reason. Lifting a line here
# is itself a change to tools/, which the report lists for the reviewer.
RESERVED = {
    "include/peak_pulse/": "Poohkao writes the queue code themselves (decided 2026-12-15)",
}

AGENT_TRAILER = re.compile(r"^co-authored-by:\s*claude\b", re.IGNORECASE | re.MULTILINE)


@dataclass
class Commit:
    sha: str
    subject: str
    body: str
    files: list[str] = field(default_factory=list)

    @property
    def role(self) -> str | None:
        match = re.match(r"(Builder|Verifier):", self.subject)
        return match.group(1) if match else None

    @property
    def by_agent(self) -> bool:
        return bool(AGENT_TRAILER.search(self.body))


def under(path: str, prefixes: tuple[str, ...]) -> bool:
    return any(path.startswith(prefix) for prefix in prefixes)


def violations(commit: Commit) -> list[str]:
    """Why this commit broke its role, one line per reason."""
    found = []
    if commit.role == "Builder":
        moved = [f for f in commit.files if under(f, VERIFICATION_PATHS)]
        if moved:
            found.append("Builder commit changes verification paths: " + ", ".join(moved))
    if commit.role == "Verifier":
        moved = [f for f in commit.files if under(f, CODE_PATHS)]
        if moved:
            found.append("Verifier commit changes queue code: " + ", ".join(moved))
    if commit.by_agent:
        for prefix, reason in RESERVED.items():
            moved = [f for f in commit.files if f.startswith(prefix)]
            if moved:
                found.append(f"agent commit changes reserved {prefix} ({reason}): "
                             + ", ".join(moved))
    return found


def _git(*args: str, cwd: Path = ROOT) -> str:
    return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True,
                          text=True).stdout


def commits(base: str, head: str, cwd: Path = ROOT) -> list[Commit]:
    """Non-merge commits reachable from head and not from base, oldest first."""
    shas = _git("rev-list", "--reverse", "--no-merges", f"{base}..{head}", cwd=cwd).split()
    result = []
    for sha in shas:
        subject = _git("log", "-1", "--format=%s", sha, cwd=cwd).strip()
        body = _git("log", "-1", "--format=%B", sha, cwd=cwd)
        files = _git("diff-tree", "--no-commit-id", "--name-only", "-r", "--no-renames",
                     "--root", sha, cwd=cwd).split("\n")
        result.append(Commit(sha, subject, body, [f for f in files if f]))
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--base", default="origin/main")
    parser.add_argument("--head", default="HEAD")
    args = parser.parse_args(argv)
    found = commits(args.base, args.head, cwd=ROOT)
    failed = False
    changed_checks: dict[str, list[str]] = {}
    for commit in found:
        for path in commit.files:
            if under(path, VERIFICATION_PATHS):
                changed_checks.setdefault(path, []).append(commit.sha[:7])
        for line in violations(commit):
            failed = True
            print(f"FAIL {commit.sha[:7]} {commit.subject}\n     {line}")
    print(f"{len(found)} commits checked between {args.base} and {args.head}.")
    if changed_checks:
        print("Verification paths changed in this range (read these in review):")
        for path, shas in sorted(changed_checks.items()):
            print(f"  {path}  ({', '.join(shas)})")
    else:
        print("No verification path changed in this range.")
    print("ROLES BROKEN" if failed else "ROLES KEPT")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
