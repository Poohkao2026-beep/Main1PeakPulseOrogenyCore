# Memory model

Two scripts answer two questions about the queues' atomics:

1. **Are the orders correct, and is each one needed?** `tools/model_check.py` runs the SPSC queue under [GenMC](https://github.com/MPI-SWS/genmc), a model checker that explores every execution a memory model allows, not a sample of them like ThreadSanitizer.
2. **Do they compile to the least the hardware needs?** `tools/codegen_check.py` reads the assembly of each push and pop for x86-64 and ARM64.

```sh
python3 tools/model_check.py --genmc /path/to/genmc   # about 5 seconds once GenMC is built
python3 tools/codegen_check.py --self-test              # needs clang++ and g++-aarch64-linux-gnu
```

The `Memory model` workflow runs both on every pull request that touches `include/`. GenMC is pinned to v0.20.0 and built against LLVM 20; the workflow shows the exact steps and caches the build.

## What GenMC proves about the SPSC queue

The harness, `tests/model_check/spsc_genmc.cpp`, includes the real header. One producer pushes numbered items, one consumer pops them and asserts each arrives whole and in order, and that the queue is empty at the end. The payload is a plain (non-atomic) 64-bit word, so an ordering bug shows up as GenMC's "non-atomic race": the consumer could read a slot the producer is still writing.

**The shipped queue passes under every model tried**, at capacities 1, 2 and 3 with 4 or 5 items, which covers waiting on a full queue, waiting on an empty one and wrapping around the ring:

| Model | What it stands for | Result |
| --- | --- | --- |
| RC11 | The C++ memory model | No errors, 1 / 27 / 353 executions |
| IMM | A model for weakly ordered hardware that compiles soundly to ARMv8 and POWER | No errors |
| TSO | x86-64 | No errors |
| ARMv8 | GenMC's ARMv8 model | No errors (see the limits below) |

**Every acquire and release is needed.** The script builds four mutants, each weakening one order to `relaxed`, and requires GenMC to find a race in each under both RC11 and IMM. All four are caught:

| Mutant | The order it weakens | What goes wrong |
| --- | --- | --- |
| `producer-release` | Producer's `release` store of `write_` | The consumer can see the new index before the item's bytes |
| `consumer-acquire` | Consumer's `acquire` load of `write_` | Same race, from the reading side |
| `consumer-release` | Consumer's `release` store of `read_` | The producer can overwrite a slot the consumer is still reading |
| `producer-acquire` | Producer's `acquire` load of `read_` | Same race, from the writing side |

So the four orders are both enough and necessary: none can be weakened, and nothing stronger (`seq_cst`) is used. This closes a gap the TSan checks leave open: [`spsc-mutation`](verification.md#why-the-mutation-check-exists) proves only that the tests notice the first mutant.

The mutants are exact text replacements on a copy of the header. If the header changes so that a pattern no longer matches once, the script stops with an error rather than testing nothing, and `tools/test_model_check.py` checks this without GenMC.

## What the assembly shows

`tests/codegen/hot_paths.cpp` wraps each push and pop in a plain function. The check compiles it at `-O2` with Clang and GCC for both architectures and counts ordering instructions per function. Every rule holds with all four compilers here (Clang 18 and GCC 13, as on the CI runner):

| | x86-64 | ARM64 |
| --- | --- | --- |
| SPSC push, pop | Plain `mov` only: no `lock`, `mfence` or `xchg` | One `ldar` (acquire load) and one `stlr` (release store), no `dmb` |
| MPMC push, pop | One `lock cmpxchg` (the slot claim), no `mfence` or `xchg` | One `ldar`, one `stlr` and one compare-and-swap with no ordering of its own, no `dmb` |

On x86-64, which is TSO, acquire and release cost nothing beyond stopping the compiler reordering, so "no fence" is the floor. On ARM64, one acquire and one release per call is the floor that GenMC's mutants show is needed. The MPMC compare-and-swap only claims a position; the slot's sequence number carries the ordering, so the claim can be relaxed.

`--self-test` proves the check can fail. It makes the producer's publish `seq_cst` (caught on x86-64, where the store becomes `xchg`) and `relaxed` (caught on ARM64, where the `stlr` disappears).

## Limits

- **Bounded, not general.** GenMC proves the harness at the sizes above, not for every capacity and item count. Small bounds catch real ordering bugs in practice, because they need only two threads and a couple of slots to show up, but this is still not a proof for all sizes.
- **MPMC is not model-checked yet.** GenMC cannot compile `ring_buffer.hpp`: the header uses `<memory>` and `<thread>`, whose libstdc++ thread support clashes with GenMC's own `pthread.h`. MPMC stays covered by TSan, its mutation check and the assembly check. A GenMC harness for it would need a cut-down copy of the queue, which would prove the copy, not the shipped code.
- **GenMC's ARMv8 mode adds little here.** The shipped queue passes it, but in testing it did not catch any of the four mutants either, even though it catches a plain message-passing bug with atomic data. It seems not to report races on non-atomic payloads the way RC11 and IMM do. The ARM64 claim therefore rests on IMM, which compiles soundly to ARMv8, plus the assembly check, not on the ARMv8 run.
- **The assembly is from these compilers and flags.** A different compiler or `-march` can change it. With `-march=armv8.3-a` or later, compilers may use `ldapr` for acquire loads, which the check accepts. Without `-march=armv8.1-a`, the ARM64 compare-and-swap is a call to `__aarch64_cas8_relax`, which picks an instruction at run time.
- **On ARM64, `release` and `seq_cst` stores are both `stlr`.** The assembly cannot tell them apart, which is why the self-test's `seq_cst` mutant is checked on x86-64 and why the "nothing stronger than needed" claim also rests on reading the source.
- **The header loses one line under GenMC.** GenMC's `<atomic>` does not treat `is_always_lock_free` as a constant expression, so the copy that GenMC reads drops the `static_assert` on it. That assert checks portability, not ordering.
- **Why GenMC and not CDSChecker.** CDSChecker checks the C++11 model only and is no longer maintained. GenMC is maintained and adds the IMM and hardware models this question needs.
