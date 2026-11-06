---
id: formats-and-platform
name: Formats, CPU and ASIO
status: shipped
since: 2026-10-22 (a91785a)
last-verified: 2026-11-05
---

# Formats, CPU and ASIO

## What it does

Umbriel Bass runs as a VST3 or CLAP plugin in your DAW, or as a standalone app on Windows. The standalone supports ASIO
for low-latency audio interfaces. It needs a CPU with AVX2 (most PCs from 2013-2015 onwards), which lets a full
A2 capture run at a few percent of one CPU core. It's free and open source.

## Why it's built this way

- **AVX2 required.** It makes the capture maths about a third cheaper. AVX2 has been standard since 2013-2015, and one
  fast build beats a slower build for everyone. Peter: "very ok it requires avx2".
- **ASIO in the standalone.** For practice and live use without a DAW, ASIO gives Windows
  interfaces low, stable latency.
- **AGPL-3.0-or-later.** Free and open source for good. Peter: "that license is fine".
- **CLAP as well as VST3.** CLAP is the open plugin standard, with hosts such as Bitwig and REAPER supporting it;
  it's the same engine, so a session sounds the same in either format.
- **Validated like a host would.** pluginval at its strictest level (VST3) and clap-validator (CLAP) run on every
  change.

## How it works

- Download the Windows build from GitHub Releases: the installer or the zip (see below).
- On a CPU without AVX2 the plugin won't load, and the installer says so and stops (see below).
- Standalone: pick ASIO in the audio settings.
- macOS and Linux builds are not available yet (Linux runs in CI for testing only).

### Installers and releases

- **What ships:** each release has two downloads and a checksum file.
  `UmbrielBass-<version>-windows-x64-setup.exe` is an installer: pick any of VST3, CLAP and the standalone app (all on
  by default), accept the AGPL licence, and it installs for every user on the PC (Windows asks for administrator
  rights). `UmbrielBass-<version>-windows-x64.zip` holds the same files (`Umbriel Bass.vst3`, `Umbriel Bass.clap`,
  `Umbriel Bass.exe`, the licence, the third-party notices and `INSTALL.txt`) for a manual install.
  `SHA256SUMS.txt` lets you check either download.
- **Where files go:** the VST3 to `C:\Program Files\Common Files\VST3`, the CLAP to
  `C:\Program Files\Common Files\CLAP`, the standalone app to `C:\Program Files\Umbriel Audio\Umbriel Bass`, with a
  Start menu shortcut.
- **Not signed yet:** until code signing is set up, Windows SmartScreen shows "Windows protected your PC" the first
  time. Choose "More info", then "Run anyway".
- **AVX2 check:** on a processor without AVX2 the installer says that Umbriel Bass needs an AVX2 processor (Intel
  Haswell or AMD Excavator, 2013-2015, and newer) and closes without installing anything, instead of installing a
  plugin that would never load. Windows reports AVX2 only from the builds that know that feature; on an older build
  that reports none of its neighbours (SSSE3, SSE4, AVX) either, setup can't tell, so it warns and asks before
  installing (a silent install goes ahead).
- **Upgrades** install over the old version in place (same folders, same component choices).
- **Uninstall** (Settings > Apps > Installed apps) removes only the files the installer put there. Your rigs, bass
  profiles, settings, autosaves and stored captures in `%APPDATA%\Umbriel Audio\Umbriel Bass` are never deleted, by an
  install, an upgrade or an uninstall.
- **How releases are made:** a version tag makes CI check the tag against the version and the changelog, build and
  test the plugin, run both validators, package the installer and zip from those same binaries and, only once every
  CI job (Linux sanitizers and REUSE too) is green, create a draft release, which the maintainer smoke-tests on a clean
  machine and publishes (RELEASING.md). Every release also adds a saved session and rig that all later versions must
  keep loading.

## Proof

- UmbrielBassBench, A2 example model at 512-sample blocks: Full 4.0% → 2.6% of one core with AVX2 (commit
  502e55f); Lite 1.1%.
- pluginval v1.0.4 passes at strictness 10 (commit f12cb15; run locally before every batch commit and in CI's Windows job on release tags or on demand).
- "Audio device types include ASIO"; "Shipped Standalone contains JUCE's ASIO backend" (mutation-checked).
- "Shipped VST3 restores a session with an A2 model and matches in-process output".
- clap-validator 0.4.1 on the Release CLAP: 44 run, 31 passed, 0 failed, 1 warning, 12 skipped (a CI step on every
  change).
- "Shipped CLAP restores a session with an A2 model and matches in-process output": hosts the real `.clap`, restores
  a saved session, and matches in-process output within 1e-4 relative RMS (mutation-checked: removing the NAM core
  from the CLAP target makes it fail).

- `tools/package.ps1` (or `./build.ps1 -Package`) builds the zip and the installer and verifies them: the zip holds
  exactly the expected files with the build's own binaries; the installer is compiled by Inno Setup and its file
  manifest lists exactly the zip's files with the same SHA-256; `SHA256SUMS.txt` matches. Mutation-checked: a zip
  with a file removed and a stray `.lib` added fails four ways. The installer itself was compiled, not run, on the
  development machine; installing, upgrading and uninstalling are part of the per-release clean-machine smoke test.
  The AVX2 check ([Code] `InitializeSetup` in `installer/UmbrielBass.iss`) compiles cleanly with Inno Setup 6 and
  `tools/package.ps1 -Verify` passes; it has not been run on a CPU without AVX2 (add it to the clean-machine smoke
  test if such a machine is at hand).
- "Version 0.1.0: session restores the recorded parameters and level"; "Version 0.1.0: rig parses, applies and plays
  at the recorded level"; "Every release has a fixture folder, the current version included" (mutation-checked: a
  session reader that drops one parameter, a renamed recorded ID and a shifted recorded level each fail).

## Listening sign-off

n/a

## Changelog

- 2026-10-22 `a91785a` — VST3 + standalone on Windows; CI build.
- 2026-10-22 `502e55f` — AVX2 build (A2-Full 4.0% → 2.6%); pluginval strictness 10; ASIO in the standalone
  (JUCE 9.0.3).
- 2026-10-22 `f12cb15` — product named Umbriel Bass (Umbriel Audio); AVX2 requirement in the README.
- 2026-10-22 `4acfa12` — licence AGPL-3.0-or-later.
- 2026-10-23 — CLAP format (`4e5e01e`).
- 2026-11-05 — Windows installer (unsigned) and zip with SHA-256 sums, draft GitHub releases from version tags,
  versioned session/rig fixtures, CHANGELOG and RELEASING (6e28c1c).
- 2026-11-05 — installer AVX2 check: stops with a clear message on a processor without AVX2 (uncommitted).
