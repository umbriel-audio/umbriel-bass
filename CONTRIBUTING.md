# Contributing

Thanks for helping make a better bass rig! Bug reports, sound feedback, and pull requests are all welcome.
Everyone taking part agrees to follow the [Code of Conduct](CODE_OF_CONDUCT.md). To report a security problem,
see [SECURITY.md](SECURITY.md) instead of opening a public issue.

## Getting started

1. Clone with submodules: `git clone --recursive https://github.com/umbriel-audio/umbriel-bass.git` (or
   `git submodule update --init --recursive` in an existing clone).
2. Install Visual Studio 2022 or 2026 with the **Desktop development with C++** workload.
3. Build and run everything: `./build.ps1 -Gates` (PowerShell). The first build downloads JUCE and takes a few minutes.

Outputs land in `build/release/UmbrielBass_artefacts/Release/` (VST3, CLAP and Standalone).

Windows is the only platform with a build script and release builds so far. CI also builds and runs the tests on
Linux under sanitizers, so keep the code portable: no compiler-specific constructs outside `#if` guards. macOS
and Linux plugin builds would be a great contribution.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains the signal flow, the threads and the code layout.

## Where to start

- [docs/good-first-issues.md](docs/good-first-issues.md): well-scoped starter tasks, each with where to look in the
  code and how to test it.
- [docs/user-guide.md](docs/user-guide.md) and [docs/FAQ.md](docs/FAQ.md): what the plugin does, from the player's
  side. A change to a control's name or behaviour updates the user guide in the same pull request.
- [docs/HOSTS.md](docs/HOSTS.md): the host matrix. Trying Umbriel Bass in a DAW and reporting the result (with the
  bug report form) is a useful contribution that needs no code.

## Licence: AGPL-3.0-or-later, no CLA

Umbriel Bass is licensed under the GNU AGPL v3 or (at your option) any later version (AGPL-3.0-or-later; see
[LICENSE](LICENSE)). JUCE's open-source licence requires AGPLv3.

- **Your contribution is licensed under the same terms**, AGPL-3.0-or-later. You keep your copyright.
- **There is no Contributor Licence Agreement, and there won't be one.** Nobody, the maintainer included, gets the
  right to relicense your work. The project stays open, under the same licence, for everyone.
- Instead, each commit carries a **Developer Certificate of Origin** sign-off (below): your statement that you have
  the right to submit the work under the project's licence.

## Sign off your commits (DCO)

Every commit in a pull request must end with a `Signed-off-by:` line whose name and email match the commit's
author. By adding it you certify the [Developer Certificate of Origin 1.1](https://developercertificate.org/). In
short: you wrote the change, or otherwise have the right to submit it under the project's open-source licence, and
you understand that the contribution and your sign-off are public and kept with the project.

Git adds the line for you:

```sh
git commit -s -m "Fix tuner reading on drop-A"
# appends: Signed-off-by: Your Name <you@example.com>
```

Use your real name (or the name you're publicly known by) and the same email as the commit author. If you forgot:
`git commit --amend -s --no-edit` fixes the last commit, and `git rebase --signoff main` signs off every commit on
your branch; then force-push. The **DCO** check on each pull request lists every commit that's missing a matching
sign-off. Merge commits are skipped.

Why this matters: open-source projects have been taken down by their own contributors. In 2014 a contributor to
the Bukkit Minecraft server project filed a DMCA notice that took down its CraftBukkit server downloads: his
GPL-licensed contributions were being distributed combined with proprietary server code, which the GPL doesn't
allow. Here, the sign-off records where each change
came from and that it was offered under the project's licence, and the dependency rule below keeps everything the
plugin is built from compatible with that licence, so every contributor's licence is honoured by every build.

## Dependencies and licences

Everything the plugin is built from must stay compatible with AGPL-3.0-or-later.

- Before adding, upgrading or removing a dependency, or copying code from elsewhere, check its licence at the exact
  version you're using. Permissive licences (MIT, BSD, Zlib, Apache-2.0, MPL-2.0) and copyleft licences compatible
  with AGPLv3 (GPL-3.0, LGPL-3.0) are fine. Proprietary, non-commercial, GPL-2.0-only and unlicensed code are not.
- The same pull request updates [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md): component, version, licence
  (SPDX), copyright holder and where the licence text lives.
- Copied code keeps its original licence header and copyright notice. `Source/analysis/Tuner.h` is an example (MIT
  code adapted into the project).
- Every file has machine-readable copyright and licence information, checked by the [REUSE](https://reuse.software)
  job in CI. New source files start with the same two SPDX lines as the files in `Source/`:

  <!-- REUSE-IgnoreStart -->
  ```cpp
  // SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
  // SPDX-License-Identifier: AGPL-3.0-or-later
  ```
  <!-- REUSE-IgnoreEnd -->

  Other files we own (docs, scripts, config) are covered by `REUSE.toml`. A file under another licence says so in
  its own SPDX lines, and that licence's text goes in `LICENSES/`.
- Don't commit `.nam` models or IR files you don't have the rights to share. Tests use NAM Core's example models,
  which come in through the submodule.

## AI-assisted contributions

Using AI tools (code assistants, agents, chat) is allowed. The rules are the same as for any other change:

- **You are responsible for it.** The human who submits the pull request is its author, signs off the DCO, and
  answers for the change in review.
- **Understand it.** Be able to explain what the change does and why, including any audio-thread or licensing
  implications. "The tool wrote it" isn't an answer in review.
- **Test it.** Run the gates yourself, and listen to tone changes. Don't submit a generated test you haven't seen
  fail.
- **No unreviewed bulk changes.** No mass reformatting, sweeping refactors or many-file generated changes you
  haven't read line by line. Keep AI-assisted pull requests as focused as any other.
- **Licences still apply.** Don't submit output that reproduces code under a licence you can't contribute.
- Saying in the pull request that you used AI help is welcome, but not required.

`CLAUDE.md` holds the project's guidance for AI coding agents. It's also a compact summary of the invariants and
gates for human readers.

## Gates

All of these must pass before a pull request is merged. Run them locally; while the repository is private, CI runs on
demand and on release tags (it will run on pull requests once the repository is public).

```powershell
./build.ps1 -Gates                     # Release build (plugin, standalone, tests) + Release tests + Debug tests
./build.ps1 -Test                      # Release build + Release tests
./build.ps1 -Test -Category Realtime   # Release build + one test category
./tools/pluginval.ps1                  # pluginval at strictness 10 against the Release VST3
./tools/clap-validator.ps1             # clap-validator against the Release CLAP
```

Run the Debug tests (they're part of `-Gates`): only the Debug build's allocation tracker catches `malloc` inside the
maths library. CI also runs the REUSE check and, on Linux, the whole suite under ASan/UBSan and RealtimeSanitizer.

Never skip, weaken or delete a test to get green. If a gate fails for a reason unrelated to your change, say so in
the pull request rather than working around it.

## Tests

- New behaviour comes with a test. Tests are JUCE `UnitTest`s in `Tests/`, one file per area (for example
  `EngineTests.cpp`, `BassEqTests.cpp`), each with a category name so `-Category` can run it alone (an unknown
  category lists the valid ones). A new test file gets its own `target_sources(UmbrielBassTests ...)` line in
  `CMakeLists.txt`. The suite is headless and uses NAM Core's bundled example models, so no audio hardware or
  downloads are needed.
- **Tests must fail when their precondition is missing.** Assert that the model actually loaded, rather than letting
  a test pass with nothing to test.
- **Mutation-check regression tests**: reintroduce the bug (or remove the mechanism), confirm the test fails, then
  restore it. Quote the failing message in the pull request.
- Anything that touches `processBlock`, `Engine`/`ModelSlot`, `NamModel::process` or model swapping is high risk:
  add or extend a test for it, and expect a careful review.

## The real-time rules

Anything that runs on the audio thread (`processBlock` and everything it calls) must not allocate or free memory,
take a blocking lock, do I/O, throw, or do unbounded work. Models are prepared off the audio thread and swapped in
through a lock-free mailbox with a crossfade; old ones are freed by the message thread. The "Audio thread does not
allocate" and Engine swap tests enforce this. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) has the thread table, and
`CLAUDE.md` has the full list of invariants and how each is enforced and proven.

## Feature registry

[docs/features/](docs/features/README.md) has one file per user-facing feature: what it does, why it's built that
way, how it works, the proof, and whether it has been signed off by ear. A user-facing change isn't done until:

- its feature file is updated, or created from [TEMPLATE.md](docs/features/TEMPLATE.md): the sections you changed,
  a dated changelog line, `status` and `last-verified`;
- its line in [docs/features/README.md](docs/features/README.md) matches.

Proof lists test names and measured numbers only. Keep these files public-facing: no private paths or links to
private notes.

## Sound changes

Tests can't tell whether a bass sounds good. For changes that affect tone, describe what to listen for in the pull
request (ideally with a before/after clip) so reviewers can A/B by ear. The feature file's listening sign-off stays
"pending" until the maintainer has listened.

## Code style

Match the existing JUCE style: 4-space indent, braces on their own line, `camelCase` members without prefixes,
`juce::` qualified names, and short comments only where the reason isn't obvious. Keep pull requests focused: one
feature or fix each.
