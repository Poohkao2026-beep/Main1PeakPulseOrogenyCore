# Local verification, Linux x86-64, 24 December 2026

Run by Claude in a 4-vCPU KVM cloud VM (Intel Xeon, Linux 6.18, Ubuntu 24.04,
CMake 3.28.3, Ninja 1.11.1) on `main` at `697b7fb`, with the `tools/verify.py`
fix from the same pull request applied. The reports say `"dirty": true` for
that reason. Nothing here comes from CI.

| File | Command | Result |
| --- | --- | --- |
| `verify-gcc13.txt`, `verify-gcc13-report.json` | `python3 tools/verify.py run --all --cxx g++` (GCC 13.3.0) | VERIFIED, 6 of 6 |
| `verify-clang18.txt`, `verify-clang18-report.json` | `python3 tools/verify.py run --all --cxx clang++` (Clang 18.1.3) | NOT VERIFIED: 5 of 6 pass; `spsc-mutation` mutant survived |
| `release-gcc12.txt` | `python3 tools/verify.py run release --cxx g++-12` (GCC 12.4.0) | passed |
| `release-clang15.txt` | `python3 tools/verify.py run release --cxx clang++-15` (Clang 15.0.7) | passed |
| `mutation-repeat.txt` | each mutation check 10 times per compiler, before the fix | see below |
| `compiler-switch.txt` | `spsc-tsan` with `g++`, then with `clang++`, before and after the fix | 0 TSan symbols in the binary before the fix, 651 after |

## Reading `mutation-repeat.txt`

The loop ran each compiler's ten runs in a row, Clang first. Before the fix,
the first run after a compiler switch built without TSan, so one GCC run of
each check "survived" for that reason. Counting only instrumented runs, GCC
caught both mutants every time and Clang caught the MPMC mutant every time.
Clang never caught the SPSC mutant, including in a separate build checked
with `nm` to contain TSan's instrumentation and run five more times by hand.
CI's `spsc-mutation (clang++)` job passed on `main`, so this depends on the
machine.
