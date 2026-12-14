# Experiments

Changes that were measured and not shipped, kept so the result can be rerun.

| Patch | Result | Where it is written up |
| --- | --- | --- |
| `spsc-cached-indices.patch` | About half as fast in `spsc_pair` on an x86-64 VM; about 1.8 times as fast on two Apple M1 (Virtual) CI runs | [docs/spsc.md](../../docs/spsc.md#measured-not-shipped-yet-cached-peer-indices) |

Apply one to a copy, never to `include/` in a commit:

```sh
mkdir -p /tmp/exp && cp -R include /tmp/exp/
patch -p1 -d /tmp/exp < benchmarks/experiments/spsc-cached-indices.patch
c++ -std=c++20 -O3 -DNDEBUG -I/tmp/exp/include benchmarks/matched_load/spsc_pair.cpp -o /tmp/exp/spsc_pair -pthread
```
