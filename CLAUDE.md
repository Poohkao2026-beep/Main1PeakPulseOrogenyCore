# PeakPulse Core

@AGENTS.md

## Commands (Linux or WSL)
```
python3 tools/verify.py doctor        # is this machine able to verify?
python3 tools/verify.py run --all     # release, asan-ubsan, tsan, mutation
```
Read `build/verify/report.json`: `"ok": true` is required.

## Windows
`tsan` and `mutation` need GCC or Clang on Linux (use WSL); MSVC cannot run them.
A Windows build alone does not verify a concurrency change.

## Honesty
- MPMC is not strictly lock-free: document that a paused thread can stall others.
- A passing TSan run covers only the interleavings that ran.
