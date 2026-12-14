# AGENTS.md

Header-only C++20 queues. Correctness under concurrency is the product.

- Before you call a change done, run `python3 tools/verify.py run --all` and read `build/verify/report.json`. It must say `"ok": true`.
- A change to a memory order in `include/` needs a test that fails under TSan without it. Prove it the way the `mutation` check does.
- Use the terms in `GLOSSARY.md`. Do not call the MPMC queue lock-free.
- Performance numbers come only from optimised, non-sanitised builds with raw output kept. See `docs/benchmarking.md`.
