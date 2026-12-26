# Duet handoff: Codex for Open Source readiness

Written by Claude on 23 December 2026 for Poohkao and ChatGPT ("Dot"). Read
this before changing anything for the application, so the two of us do not
redo or undo each other's work.

## The goal and the bar

Poohkao wants this repository to be considered for OpenAI's Codex for Open
Source program. Its application page says reviewers look at **repository
usage, ecosystem importance and evidence of active maintenance**, and that a
project that does not fit but plays an important role should apply anyway and
explain why. The form asks only for name, ChatGPT email, public profile URL,
public repository URL, and whether the applicant is the primary or a core
maintainer.

## Where the repository stands (checked 23 December 2026, updated 26 December)

Strong: verification. CI on GCC, Clang and MSVC, Linux x86-64 and ARM64,
sanitizers, mutation checks that prove the tests catch a weakened memory
order, GenMC for the SPSC orders, a role check on commits, and benchmark
results with raw files and setup.

Weak, in order of what matters to the program:

1. **Usage.** 1 star, 0 forks, 0 watchers, 3 unique visitors in 14 days. No
   known downstream user. Code cannot fix this.
2. **Release.** Done: 0.1.0 was published as a pre-release on 25 December,
   with a dated changelog.
3. **Open pull requests.** Done: #23 to #30 merged, and #3, #9 and #13 closed
   as stale. Only #22 is open.
4. **Speed versus the queues people already use.** The comparison in
   `benchmarks/compare` shows
   the SPSC queue moving fewer items per second than `rigtorp::SPSCQueue`
   and `moodycamel::ReaderWriterQueue` on a shared VM. "Faster" is not a
   claim this project can make today.
5. **Focus and discoverability.** The name and README still mention a
   geological simulation, the repository has no topics, and its description
   names only the MPMC queue. Only Poohkao can change the description and
   topics.
6. macOS CI jobs are sometimes cancelled for lack of a runner and need a
   re-run.

## Pull requests from Claude, and the files each touches

None changes `include/`. All were merged on 25 December 2026.

| PR | What | Files |
| --- | --- | --- |
| #25 | Comparison benchmark against rigtorp and moodycamel, first results, smoke workflow | `benchmarks/compare/CMakeLists.txt`, `benchmarks/compare/compare.cpp`, `benchmarks/compare/README.md`, `benchmarks/results/compare-linux-x86_64-2026-12-23/*`, `.github/workflows/compare-smoke.yml` |
| #26 | Changelog, release steps, code of conduct, feature request template | `CHANGELOG.md`, `docs/releasing.md`, `CODE_OF_CONDUCT.md`, `.github/ISSUE_TEMPLATE/feature_request.md`, `.github/ISSUE_TEMPLATE/config.yml` |
| #28 | Readiness pass: claim map, `verify.py` fresh-cache fix, SPSC test fix for Clang, editor settings, local run evidence | `docs/claims.md`, `docs/verification.md`, `tools/verify.py`, `tools/test_verify.py`, `tests/progress_contract/spsc.cpp`, `.editorconfig`, `.gitignore`, `benchmarks/results/verify-linux-x86_64-2026-12-24/*` |
| this one | This handoff | `docs/duet/HANDOFF.md` |

Earlier open PRs, for overlap checks:

| PR | What | Files |
| --- | --- | --- |
| #24 | Includes #23; usage example, contributing guide, security policy, bug and PR templates | `README.md`, `AGENTS.md`, `docs/agent-contract.md`, `CONTRIBUTING.md`, `SECURITY.md`, `.github/ISSUE_TEMPLATE/bug_report.md`, `.github/pull_request_template.md` |
| #22 | Tiny-ring MPMC lifetime test (draft) | `tests/adversarial/mpmc_tiny_capacity_lifetime.cpp`, `docs/mpmc-proof-and-measurement-gates.md`, `.github/workflows/mpmc-tiny-ring-verifier.yml` |
| #9 | Package config at the root (conflicts with `main`; **changes `include/`**, which is now reserved) | many, see the PR |
| #3, #13 | Old README rewrite; Claude Code setup | `README.md`; `CLAUDE.md`, `.claude/settings.json` |

#25, #26 and #28 touch no file that #22 or #24 touches, and none touches another's files. #26 and #24 both add files
under `.github/ISSUE_TEMPLATE/`, with different names.

## Split of work

- **Claude:** the PRs above and this note.
- **Dot (in progress, per Poohkao):** verify the downstream CMake experience
  (install, `find_package`, FetchContent) and SET-PULSE reproducibility, check
  overlap with the PRs above, and consolidate verified evidence for the
  application. Claude has not touched either area.

## Names that do not exist in this repository

A readiness brief on 24 December named some build settings that are not here.
The real ones: options `PEAK_PULSE_BUILD_TESTS` and `PEAK_PULSE_BUILD_BENCHMARKS`
(with an underscore after PEAK); presets `dev`, `asan` (ASan with UBSan),
`tsan` and `release`; workflow `verify.yml`. There is no `asan-ubsan`,
`hardened-release` or `bench` preset and no `peakpulse-verify.yml`. The claim
map is `docs/claims.md`, because `docs/VERIFICATION.md` would be the same file
as the existing `docs/verification.md` on macOS and Windows.

## Open items Dot could take

- Review #28's fix for Clang 18 missing the SPSC mutant: the threaded test's
  queue moved to the heap because Clang's TSan skipped the stack local. Check
  whether any other test keeps shared state in a local the same way.

- Run `benchmarks/compare` on Poohkao's MacBook Pro (no `--cpus` on macOS)
  and add the results beside the Linux run.
- Add `boost::lockfree::spsc_queue` to the comparison as an optional
  competitor when Boost is found.
- Draft a vcpkg port or Conan recipe that points at the v0.1.0 tag.
- Review #25's numbers independently: the wide spread in PeakPulse's runs
  and the slow Clang build of rigtorp are not explained.

## Only Poohkao can do

- Decide what to do with #22, the last open pull request.
- Repository settings: add topics (for example `cpp20`,
  `spsc-queue`, `mpmc-queue`, `concurrency`, `ring-buffer`, `header-only`),
  update the description to name both queues, and enable private
  vulnerability reporting. The `main` ruleset already requires the checks.
- Decide whether to rename the repository and drop the simulation from the
  README.
- Write any queue code, and investigate the throughput gap.
- Submit the application and anything posted publicly.

## Earning real users

Usage is the program's first criterion and the only one this repository
cannot show yet. What would earn it honestly:

1. **Pick one use case and lead with it.** The SPSC queue with its
   verification is the clearest offer: "a bounded SPSC queue whose memory
   orders are model-checked and mutation-tested in CI." Put that sentence,
   the usage example and a link to the evidence at the top of the README.
2. **Shipped 0.1.0** on 25 December, so people can depend on a version.
3. **The comparison is published as it is**, slower numbers included. An honest
   comparison earns more trust from C++ readers than a flattering one.
4. **Share the verification method, not the queue.** A short write-up on
   mutation-testing memory orders with TSan and GenMC is useful to people who
   will never use this queue, and brings readers to the repository. Places:
   r/cpp, the C++ Slack and Discord, Hacker News "Show HN".
5. **Contribute upstream where it fits.** If the mutation or GenMC harness
   finds anything in other queues, report it to them with the evidence.
6. **Answer every issue and PR quickly.** Fast replies are visible evidence
   of active maintenance.

What the application can truthfully say today: an actively maintained,
early-stage C++20 queue library with unusually strong verification and a
public, reproducible benchmark record, with one maintainer and no known
production users yet.
