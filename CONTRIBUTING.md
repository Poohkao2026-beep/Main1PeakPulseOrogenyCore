# Contributing

This is an early-stage library with one maintainer. Bug reports, failing test
cases and documentation fixes are the most useful contributions.

## Report a bug

Open an issue with the commit, compiler and version, operating system, CPU
architecture, the commands you ran and what happened. For a concurrency
failure, include the sanitizer output and how often it reproduces.

## Send a change

- The queue code in `include/peak_pulse/` is reserved for the maintainer.
  Propose changes to it in an issue.
- Start each commit subject with `Builder:` (code) or `Verifier:` (tests,
  tools, benchmarks, workflows). Keep the two in separate commits.
- Run `python3 tools/verify.py run --all` and check that
  `build/verify/report.json` says `"ok": true`.
- Do not weaken a check to make it pass.
- Performance numbers need an optimised, non-sanitised build, the raw output
  and the machine details. See [benchmarking](docs/benchmarking.md).
- Say which parts AI tools wrote.
