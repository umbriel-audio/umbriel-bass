# Contributing

Thanks for helping make a better bass rig! Bug reports, sound feedback, and pull requests are all welcome.

## Getting started

1. Clone with submodules: `git clone --recursive <repo-url>` (or `git submodule update --init --recursive`).
2. Install Visual Studio 2022 or 2026 with the **Desktop development with C++** workload.
3. Build and run everything: `./build.ps1 -Gates` (PowerShell). The first build downloads JUCE and takes a few minutes.

Outputs land in `build/release/UmbrielBass_artefacts/Release/` (VST3 and Standalone).

Windows is the only platform with a build script and CI so far. macOS and Linux support (CMake already does most
of the work) would be a great contribution.

## Before opening a pull request

- `./build.ps1 -Gates` passes. CI runs the same gates on every pull request, plus pluginval at strictness 10
  (`./tools/pluginval.ps1` runs it locally) and a [REUSE](https://reuse.software) licence check.
- New behavior comes with a test in `Tests/UmbrielBassTests.cpp`, in the class for its area (Model, Audio, Realtime,
  State or Shipped); `./build.ps1 -Test -Category Realtime` runs one area. The suite is headless and uses NAM Core's
  bundled example models, so no audio hardware or downloads are needed.
- Tests must fail when their precondition is missing. Assert that the model actually loaded, rather than letting a
  test pass with nothing to test.
- Keep pull requests focused; one feature or fix each.
- New source files start with the same two SPDX lines (copyright and licence) as the files in `Source/`. Code
  copied from elsewhere keeps its original licence header, and the same pull request adds it to
  `THIRD_PARTY_NOTICES.md`.

## The real-time rules

Anything that runs inside `processBlock` (the audio thread) must not allocate or free memory, take a blocking
lock, throw, or do unbounded work. Models are prepared off the audio thread and swapped in by pointer. The
"Audio thread does not allocate" test enforces the allocation rule. Run the Debug tests too, since only they catch
`malloc`. `CLAUDE.md` has the full list of invariants and how each is enforced.

## Models and IRs

Don't commit `.nam` models or IR files you don't have the rights to share. Tests use NAM Core's example models,
which come in through the submodule.

## Sound changes

Tests can't tell whether a bass sounds good. For changes that affect tone, describe what to listen for in the pull
request (ideally with a before/after clip) so reviewers can A/B by ear.

## License

The project is licensed under the GNU AGPL v3 or (at your option) any later version (AGPL-3.0-or-later; JUCE's
open-source licence requires AGPLv3). By contributing, you agree that your contribution
is licensed under the same terms.
