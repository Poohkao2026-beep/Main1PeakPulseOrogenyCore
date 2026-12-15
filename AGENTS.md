# AGENTS.md

Header-only C++20 queues. Correctness under concurrency is the product.

- Before you call a change done, run `python3 tools/verify.py run --all` and read `build/verify/report.json`. It must say `"ok": true`.
- A change to a memory order in `include/` needs a test that fails under TSan without it. Prove it the way the `mutation` check does.
- Use the terms in `GLOSSARY.md`. Do not call the MPMC queue lock-free.
- Performance numbers come only from optimised, non-sanitised builds with raw output kept. See `docs/benchmarking.md`.
- Start each commit subject with `Builder:` or `Verifier:`. A Builder commit changes code, not `tests/`, `tools/`, `benchmarks/latency/` or a workflow; a Verifier commit changes checks, not `include/`. `tools/role_check.py` checks this in CI. See `docs/tamper-resistance.md`.
- Do not change `include/peak_pulse/`. Poohkao writes the queue code themselves. Propose a change in an issue or a doc instead.
- Never loosen a check, a threshold or a planted bug to get a pass. If a check is wrong, fix it in its own Verifier commit and say why.
- The full contract, with the invariants, the files you may edit, the gates and a prompt template, is in `docs/agent-contract.md`.
