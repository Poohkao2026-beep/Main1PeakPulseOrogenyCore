# Memory model

Two scripts answer two questions about the queues' atomics:

1. **Are the orders correct, and is each one needed?** `tools/model_check.py` runs the SPSC queue under [GenMC](https://github.com/MPI-SWS/genmc), a model checker that explores every execution a memory model allows, not a sample of them like ThreadSanitizer.
2. **Do they compile to the least the hardware needs?** `tools/codegen_check.py` reads the assembly of each push and pop for x86-64 and ARM64.

```sh
python3 tools/model_check.py --genmc /path/to/genmc   # about 5 seconds once GenMC is built
python3 tools/codegen_check.py --self-test              # needs clang++ and g++-aarch64-linux-gnu
```

A committed run, unedited, is in [benchmarks/results/genmc-2026-12-15](../benchmarks/results/genmc-2026-12-15/). The `Memory model` workflow runs both on every pull request that touches `include/`. GenMC is pinned to v0.20.0 and built against LLVM 20; the workflow shows the exact steps and caches the build.

## Walkthrough: why each order is there

An `acquire` load that reads the value a `release` store wrote makes everything the storing thread did before the store visible to the loading thread after the load. Every non-relaxed order in the queues exists to create one such edge, and each edge protects one slot from being read and written at the same time.

### SPSC (`spsc_ring_buffer.hpp`)

Each side owns one index and only reads the other's, so two edges suffice, one in each direction.

| Line | Order | Pairs with | Why it is needed | Why nothing stronger is |
| --- | --- | --- | --- | --- |
| `try_push`: `write_.load` | relaxed | nothing | Only the producer writes `write_`, so it always reads its own last value | |
| `try_push`: `read_.load`, only when the cached copy says full | acquire | consumer's `read_.store` | The consumer's last read of a slot must finish before the producer reuses it | One edge per hand-back; no third thread observes the order |
| `try_push`: `write_.store` | release | consumer's `write_.load` | The item's bytes must be visible before the index that announces them | Same |
| `try_pop`: `read_.load` | relaxed | nothing | Only the consumer writes `read_` | |
| `try_pop`: `write_.load`, only when the cached copy says empty | acquire | producer's `write_.store` | The other half of the publish edge | Same |
| `try_pop`: `read_.store` | release | producer's `read_.load` | The other half of the hand-back edge | Same |

**Cached copies.** Each side also keeps a plain copy of the other side's index (`read_cache_`, `write_cache_`) and loads the atomic only when the copy says full or empty. The copy needs no order of its own: only its owner reads or writes it, and the value in it came from an acquire load, so the edge that load created still covers every slot the copy lets the caller use. A stale copy can only lag, which makes the queue look fuller or emptier than it is, never the reverse.

`seq_cst` would add a single total order over all four operations. Nothing here needs one: each index has one writer, and neither thread makes a decision from the relative order of two different indices. That is also why each SPSC call takes a bounded number of steps and needs no read-modify-write at all.

### MPMC (`ring_buffer.hpp`)

Several producers race for the same position, so a slot's ownership travels through its own sequence number rather than through the two position counters.

- **Reservation, relaxed compare-and-swap.** `enqueue_position_` and `dequeue_position_` only hand out unique positions. Winning the CAS publishes nothing, because the slot's data is guarded by its sequence number, so the CAS needs no ordering.
- **Producer reads the slot's sequence with acquire.** It pairs with the consumer's release when the slot was last freed, so the previous object's destruction finishes before the new one is built in the same bytes.
- **Producer stores `position + 1` with release.** The constructed object becomes visible to the consumer that loads this value. The `mutation` check weakens exactly this store and requires ThreadSanitizer to report a race.
- **Consumer reads the sequence with acquire and stores `position + Capacity` with release.** The two halves of the same two edges, in the other direction.

**ABA.** Positions are `size_t` counters (64 bits on every platform CI builds) that are never reused, and a slot's sequence carries the lap number as well as the index. A stale position matches a slot only after the counter has wrapped, which takes 2^63 operations. That is why no tagged pointers or hazard pointers are needed.

**Not lock-free.** A producer paused between winning the CAS and its release store leaves that slot unpublished, and consumers that reach it wait. See the README.

### x86-64 and ARM64

The C++ orders above are the contract. What they cost depends on the hardware, and `tools/codegen_check.py` checks the result:

- **x86-64 (TSO)** never reorders a load with an earlier load or a store with an earlier store, so acquire loads and release stores compile to plain `mov`. The orders still matter: they stop the compiler from reordering, and they are what makes the code correct on ARM. Only the MPMC compare-and-swap costs a locked instruction.
- **ARM64** reorders freely, so each acquire is an `ldar` (or `ldapr`) and each release an `stlr`. These are one-way barriers on single accesses, cheaper than the full `dmb` fence that `seq_cst` fences would need.

## What GenMC proves about the SPSC queue

The harness, `tests/model_check/spsc_genmc.cpp`, includes the real header. One producer pushes numbered items, one consumer pops them and asserts each arrives whole and in order, and that the queue is empty at the end. Each push and pop is attempted once, and GenMC drops the executions in which that attempt fails. A retry loop would not terminate under GenMC, because a failed call refreshes its cached index, which is a store. Dropping failed attempts loses nothing: a failed call touches no slot, and it leaves its copy equal to its own position, so a retry would reload the index anyway, and every value a retry could read the single attempt can read too. The payload is a plain (non-atomic) 64-bit word, so an ordering bug shows up as GenMC's "non-atomic race": the consumer could read a slot the producer is still writing.

**The shipped queue passes under every model tried**, at capacities 1, 2 and 3 with 4 or 5 items, which covers waiting on a full queue, waiting on an empty one and wrapping around the ring:

| Model | What it stands for | Result |
| --- | --- | --- |
| RC11 | The C++ memory model | No errors, 1 / 12 / 51 executions |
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

A run that ends with no complete execution, because every one was dropped, checked nothing; the script reports it as `vacuous` and fails, rather than counting it as a pass. The mutants are exact text replacements on a copy of the header. If the header changes so that a pattern no longer matches once, the script stops with an error rather than testing nothing, and `tools/test_model_check.py` checks this without GenMC.

## What the assembly shows

`tests/codegen/hot_paths.cpp` wraps each push and pop in a plain function. The check compiles it at `-O2` with Clang and GCC for both architectures and counts ordering instructions per function. Every rule holds with all four compilers here (Clang 18 and GCC 13, as on the CI runner):

| | x86-64 | ARM64 |
| --- | --- | --- |
| SPSC push, pop | Plain `mov` only: no `lock`, `mfence` or `xchg` | One `ldar` (acquire load) and one `stlr` (release store), no `dmb` |
| MPMC push, pop | One `lock cmpxchg` (the slot claim), no `mfence` or `xchg` | One `ldar`, one `stlr` and one compare-and-swap with no ordering of its own, no `dmb` |

No push, pop or spin may call out of the function: a `call`, `bl` or tail call is where an allocation, a lock or a system call would show, so the check counts them and expects none. The one allowed call is GCC's ARM64 helper for the relaxed compare-and-swap, below.

On x86-64, which is TSO, acquire and release cost nothing beyond stopping the compiler reordering, so "no fence" is the floor. On ARM64, one acquire and one release per call is the floor that GenMC's mutants show is needed. The MPMC compare-and-swap only claims a position; the slot's sequence number carries the ordering, so the claim can be relaxed.

`--self-test` proves the check can fail. It makes the producer's publish `seq_cst` (caught on x86-64, where the store becomes `xchg`) and `relaxed` (caught on ARM64, where the `stlr` disappears), puts a function call inside SPSC push (caught on x86-64), and removes ARM's `yield` from the spin (caught on ARM64).

## Limits

- **Bounded, not general.** GenMC proves the harness at the sizes above, not for every capacity and item count. Small bounds catch real ordering bugs in practice, because they need only two threads and a couple of slots to show up, but this is still not a proof for all sizes.
- **MPMC is not model-checked yet.** GenMC cannot compile `ring_buffer.hpp`: the header uses `<memory>` and `<thread>`, whose libstdc++ thread support clashes with GenMC's own `pthread.h`. MPMC stays covered by TSan, the assembly check, and [`tools/mutate_atomics.py`](verification.md#every-atomic-not-just-one), which weakens each of its five strong orders in turn and requires a test to fail. That run is how the untested copying push was found. A GenMC harness for it would need a cut-down copy of the queue, which would prove the copy, not the shipped code.
- **GenMC's ARMv8 mode adds little here.** The shipped queue passes it, but in testing it did not catch any of the four mutants either, even though it catches a plain message-passing bug with atomic data. It seems not to report races on non-atomic payloads the way RC11 and IMM do. The ARM64 claim therefore rests on IMM, which compiles soundly to ARMv8, plus the assembly check, not on the ARMv8 run.
- **The assembly is from these compilers and flags.** A different compiler or `-march` can change it. With `-march=armv8.3-a` or later, compilers may use `ldapr` for acquire loads, which the check accepts. Without `-march=armv8.1-a`, the ARM64 compare-and-swap is a call to `__aarch64_cas8_relax`, which picks an instruction at run time.
- **On ARM64, `release` and `seq_cst` stores are both `stlr`.** The assembly cannot tell them apart, which is why the self-test's `seq_cst` mutant is checked on x86-64 and why the "nothing stronger than needed" claim also rests on reading the source.
- **The header loses one line under GenMC.** GenMC's `<atomic>` does not treat `is_always_lock_free` as a constant expression, so the copy that GenMC reads drops the `static_assert` on it. That assert checks portability, not ordering.
- **Why GenMC and not CDSChecker.** CDSChecker checks the C++11 model only and is no longer maintained. GenMC is maintained and adds the IMM and hardware models this question needs.
