# Experiments

Changes kept as patches so that a measurement can be rerun.

| Patch | Status | Where it is written up |
| --- | --- | --- |
| `spsc-cached-indices.patch` | Shipped after the December 2026 gate; reverse it to get the previous header | [docs/spsc.md](../../docs/spsc.md#cached-peer-indices) |

Apply or reverse one on a copy, never on `include/` in a commit:

```sh
mkdir -p /tmp/exp && cp -R include /tmp/exp/
patch -R -p1 -d /tmp/exp < benchmarks/experiments/spsc-cached-indices.patch   # the header before the change
c++ -std=c++20 -O3 -DNDEBUG -I/tmp/exp/include benchmarks/matched_load/spsc_pair.cpp -o /tmp/exp/spsc_pair -pthread
```
