# Working with coding agents

Poohkao owns the C++20 core: the queues, their memory orders, their layout and
what they promise. A coding agent is a fast contractor that works inside a
locked contract. It may write tests, harnesses, benchmarks, scripts, CI and
docs against the boundaries below, and nothing it writes may weaken them.

This contract describes how changes are made now. Earlier commits credited to
GitHub Copilot and Claude did change the queue code.

Every rule here is either checked by code that runs in CI, or marked
**planned** with what is missing. A rule nobody checks is a wish, so it says so.

## Frozen invariants

These hold today. An agent does not change them, and each one has a check that
fails if it breaks.

| Invariant | Where it lives | What fails if it breaks |
|---|---|---|
| No heap allocation on push or pop once the queues and threads exist | the queues in `include/peak_pulse/` | `tests/adversarial/alloc_guard.cpp` aborts the process on any allocation after it is armed. Its self-test build allocates on purpose and must abort, so the guard is shown to be live. Runs in the Product contract, Verify (arm64) and macOS jobs. |
| The hot paths call nothing: no allocator, lock or library call | `push` and `pop` in both queues | `tools/codegen_check.py` reads the assembly from GCC and Clang for x86-64 and ARM64 and fails on any call or tail call. `--self-test` shows the check can fail. Memory model workflow. |
| Every memory order is explicit and each one is needed | `std::memory_order_*` in `include/peak_pulse/` | `tools/mutate_atomics.py` weakens each `acquire`, `release`, `acq_rel` and `seq_cst` to `relaxed` in turn, and the TSan suites must catch every one (9 of 9 today). The `mutation` and `spsc-mutation` checks do the same for the publication stores, on x86-64 and Apple Silicon. GenMC proves the SPSC orders over every interleaving (`tools/model_check.py`). |
| Ordering costs no more than it must | the same hot paths | `tools/codegen_check.py` counts fences, locked instructions and acquire or release instructions per call on each architecture. |
| The SPSC indices sit on their own cache lines: 128 bytes on Apple Silicon, 64 elsewhere | `spsc_cache_line_size` in `spsc_ring_buffer.hpp` | `static_assert`s in `tests/progress_contract/spsc.cpp` pin the line size and the queue's alignment and size. |
| No data race, memory error or undefined behaviour on any path the tests reach | everything | the `tsan`, `spsc-tsan` and `asan-ubsan` checks in `tools/verify.py`, with GCC and Clang. |
| Warnings are errors | `cmake/CompilerWarnings.cmake` | `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wold-style-cast` with `-Werror` (`/W4 /WX` on MSVC), on by default. |
| The MPMC queue is not called lock-free | docs, comments, commit messages | review, and `GLOSSARY.md`. Its atomics are lock-free, but consumers cannot skip a slot a paused producer has not published, so its progress guarantee is weaker. Say "non-blocking try API". |

**Planned:** the MPMC queue's cache-line layout is written in the header but no
test pins it yet. A GenMC proof for the MPMC queue and a benchmark regression
gate on a pinned, idle runner are on the [roadmap](../README.md#roadmap).
Deterministic replay is SET-PULSE's invariant, not this repo's.

## What an agent may and may not edit

| Path | Agent |
|---|---|
| `include/peak_pulse/` | **No.** Reserved for Poohkao. `tools/role_check.py` fails any commit with a `Co-Authored-By: Claude` trailer that touches it. Propose a change in an issue or a doc. |
| `tests/`, `tools/`, `benchmarks/`, `.github/workflows/` | Yes, in a `Verifier:` commit. |
| `docs/`, `README.md`, `GLOSSARY.md`, `examples/`, `packaging/` | Yes. |
| `benchmarks/results/` | Only raw output from a real run, with its machine block. Never edited by hand. |

Commit subjects start with `Builder:` or `Verifier:`. A Builder commit may not
touch a verification path and a Verifier commit may not touch `include/`, so
the code and the checks that judge it never move together unseen.
`tools/role_check.py` checks this on every pull request and lists every
verification path the range changed, for the reviewer to read.

## Do not

- Do not change a memory order, an `alignas`, an atomic or a public signature
  in `include/peak_pulse/`.
- Do not add a heap allocation, a lock or a call to anything a push or pop
  reaches.
- Do not loosen a check, a threshold, an expected failure or a planted bug to
  get a pass. If a check is wrong, fix it in its own Verifier commit and say why.
- Do not skip, disable or quarantine a test.
- Do not quote a performance number from a sanitised or debug build, or one
  without its raw output and machine block. See [benchmarking](benchmarking.md).
- Do not rewrite history, force-push, merge or close a pull request.

## Verification gates

Run these before calling a change done. CI runs the same commands on every
pull request.

```sh
python3 tools/verify.py doctor                    # is the toolchain able to run them
python3 tools/verify.py run --all                 # release, asan-ubsan, tsan, mutation, spsc-tsan, spsc-mutation
python3 -m unittest discover -s tools -p 'test_*.py'
python3 tools/mutate_atomics.py --cxx g++ --jobs 4
python3 tools/codegen_check.py --self-test
python3 tools/role_check.py --base origin/main --head HEAD
```

`build/verify/report.json` must say `"ok": true`. `verify.py list` says what
each check proves and what it does not. The GenMC proof needs a GenMC build:
`python3 tools/model_check.py --genmc PATH`. [Verification](verification.md)
lists every CI job.

A green run is necessary, not sufficient. Review an agent's diff for scope
creep: edits nobody asked for near the hot path, wider visibility, a new
`const_cast`, or a shortcut around an error.

## Prompt template

One deliverable per prompt, with the boundaries spelled out.

> **Task:** [one deliverable, for example a stress test for wrap-around with a
> 4x4 MPMC load]
> **Files allowed to edit:** [exact paths]
> **Read-only reference files:** [the headers and tests that define the contract]
> **Invariants (must hold):** [two to four from the table above]
> **Do NOT:** [the forbidden changes]
> **Verification:** [the exact commands the result must pass]

A filled-in example:

> **Task:** Add a test that the MPMC copying push delivers each item exactly
> once with four producers and four consumers.
> **Files allowed to edit:** `tests/ring_buffer_stress_tests.cpp`
> **Read-only reference files:** `include/peak_pulse/ring_buffer.hpp`,
> `tests/ring_buffer_tests.cpp`
> **Invariants (must hold):** no allocation on push or pop; every memory order
> stays as it is; the MPMC queue is not called lock-free.
> **Do NOT:** edit anything under `include/`; change an existing test's
> expectation; add a sleep to make a race go away.
> **Verification:** `python3 tools/verify.py run --all` reports `"ok": true`,
> and `python3 tools/mutate_atomics.py` kills every mutant.

That example is the test `CopyingPushDeliversExactlyOnceWithFourByFourMpmc`.
It was written because the atomic mutants showed a weakened order in the
copying push passed every earlier test.

## What only the owner can do

Turn on branch protection for `main` with these checks required. Until then CI
reports a failure but nothing stops a merge.
