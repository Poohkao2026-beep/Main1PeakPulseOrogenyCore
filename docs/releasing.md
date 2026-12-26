# Releasing

Only the maintainer tags a release. This page lists the steps so a release is
the same every time. They were first used for 0.1.0 on 25 December 2026.

## Before tagging

1. `main` is green on every CI job, including macOS arm64. A job that was
   cancelled for lack of a runner counts as not run.
2. `python3 tools/verify.py run --all` on a clean clone reports `"ok": true`
   in `build/verify/report.json`.
3. The version in `CMakeLists.txt` (`project(... VERSION x.y.z)`) is the
   version you are about to tag.
4. `CHANGELOG.md` has a section for that version with today's date, and the
   `[Unreleased]` section is empty again.
5. The README makes no claim the changelog or the results folders cannot back.

## Tag and publish

```sh
git switch main
git pull --ff-only
git tag -a v0.1.0 -m "PeakPulse 0.1.0"
git push origin v0.1.0
```

Then, on GitHub, choose **Releases > Draft a new release**, pick the tag, and
paste that version's changelog section as the notes. Mark it as a
pre-release while the version is below 1.0.0.

## After tagging

- Build [the installed-consumer example](../examples/installed-consumer/README.md)
  against a fresh install of the tag, so the release is known to work from
  outside this source tree.

- A tagged release is what package managers need. A vcpkg port or a Conan
  recipe can point at the tag's source archive once it exists.
