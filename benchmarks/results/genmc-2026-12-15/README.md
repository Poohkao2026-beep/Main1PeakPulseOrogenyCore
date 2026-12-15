# GenMC model check, 15 December

`console.txt` and `report.json` are the unedited output of:

```sh
python3 tools/model_check.py --genmc /path/to/genmc
```

with GenMC v0.20.0 (commit fab5bba, LLVM 20.1.2) on Linux x86_64.

**Result: PROVED, 20 of 20 runs as expected.**

- The shipped SPSC queue (`tests/model_check/spsc_genmc.cpp`) is verified under
  four memory models (RC11, IMM, TSO, ARMv8) at three sizes: capacity 1 with 4
  items, capacity 2 with 4 items, and capacity 3 with 5 items. GenMC explores
  every execution the model allows: up to 51 at the largest size.
- Each of the four weakened orders (producer acquire or release, consumer
  acquire or release) is caught as a data race under RC11 and IMM. That shows
  the harness can fail, so its passes mean something.

What it does not cover: the MPMC queue, and sizes beyond those above. The MPMC
queue's orders are checked by ThreadSanitizer stress tests and by
`tools/mutate_atomics.py`, which weakens every strong order in both queues and
requires a test to fail for each.
