# Releasing Umbriel Bass

How a version goes from `main` to a published GitHub release. Windows x64 only for now; the steps are run by the
maintainer (CI never publishes anything by itself).

## What a release contains

| File | What |
|---|---|
| `UmbrielBass-<version>-windows-x64-setup.exe` | Unsigned Inno Setup installer (`installer/UmbrielBass.iss`): VST3 to `%CommonProgramFiles%\VST3`, CLAP to `%CommonProgramFiles%\CLAP`, the standalone app to `%ProgramFiles%\Umbriel Audio\Umbriel Bass` with a Start menu shortcut; each component selectable; AGPL licence page; uninstaller. |
| `UmbrielBass-<version>-windows-x64.zip` | The same files for a manual install: `Umbriel Bass.vst3` (bundle), `Umbriel Bass.clap`, `Umbriel Bass.exe`, `LICENSE`, `THIRD_PARTY_NOTICES.md`, `INSTALL.txt`. |
| `SHA256SUMS.txt` | SHA-256 of both (`sha256sum -c` format). |

`<version>` is the CMake project `VERSION` in `CMakeLists.txt`, the one source of truth: the binaries' version
resources, the artefact names, the installer and the fixture folder all come from it. User data lives in
`%APPDATA%\Umbriel Audio\Umbriel Bass` (rigs in `Rigs\`, bass profiles, UI settings, standalone autosaves, the model
store); no installer, upgrade or uninstall ever touches it.

**The installer's `AppId` (`{2CE5839C-40A0-42A1-84E6-86A75EE72B50}` in `installer/UmbrielBass.iss`) never changes.**
Windows and Inno Setup use it to recognise an existing install and upgrade it in place; a new id would install a
second copy beside the old one. The plugin IDs (VST3 codes, CLAP ID) are frozen the same way (`CMakeLists.txt`).

## Steps

1. **Version bump.** Set `project(UmbrielBass VERSION x.y.z ...)` in `CMakeLists.txt` (numbers only: Windows version
   resources and the installer need `MAJOR.MINOR.PATCH`). Semantic versioning; 0.x releases are GitHub pre-releases.
2. **Fixtures.** Build Release (`./build.ps1`), then generate the version's fixture folder (a session and a rig saved
   by this version, checked by every later build):

   ```powershell
   $env:UMBRIEL_WRITE_VERSION_FIXTURES = "$PWD\Tests\fixtures\versions"
   & .\build\release\UmbrielBassTests_artefacts\Release\UmbrielBassTests.exe VersionFixtures
   Remove-Item Env:UMBRIEL_WRITE_VERSION_FIXTURES
   ```

   Never edit or delete an older folder. The `VersionFixtures` tests fail until the current version has one. See
   `Tests/fixtures/versions/README.md`.
3. **Changelog.** In `CHANGELOG.md`, rename `## [Unreleased]` to `## [x.y.z] - YYYY-MM-DD` (and start a new empty
   `Unreleased` above it). Plain, user-facing language. The release job uses this section as the release notes and
   fails if it is missing.
4. **Feature registry.** Every feature file in `docs/features/` touched since the last release is closed out
   (status, last-verified, changelog line with the commit hash).
5. **Local gates**, all green on the release commit:

   ```powershell
   ./build.ps1 -Gates -Package      # Release + Debug tests, then dist/ (zip, installer, SHA256SUMS.txt), verified
   ./tools/pluginval.ps1
   ./tools/clap-validator.ps1
   ```

   Also run the 8-hour soak (`./build.ps1 -Soak -SoakSeconds 28800 -SoakCategory Soak`) before a release candidate.
6. **Commit and tag.** Commit the bump, the fixtures and the changelog; then `git tag vx.y.z` on that commit and push
   the tag (`git push origin vx.y.z`). The tag must equal `v` + the CMake version; packaging fails otherwise.
7. **CI draft release.** The tag runs `.github/workflows/ci.yml`: the Windows job builds, runs the Release tests,
   pluginval and clap-validator, then (tags only) packages and verifies the zip and installer from those same
   binaries; the release job creates a **draft** GitHub release for the tag with both artefacts, `SHA256SUMS.txt` and
   the changelog section. A first step checks the tag, the CMake version and the changelog section before anything
   builds. The release job waits for every job on the tag run (Windows, the Linux sanitizer and RTSan jobs, REUSE), so
   no draft appears unless all are green. With the repository secret `T3K_PUBLISHABLE_KEY` set, the release build
   includes the TONE3000 key; without it TONE3000 shows as not configured.

   **Before the first tag with that secret set** (once, and again if the TONE3000 code changes much): the local gates
   build without a key, so prove a key-compiled build passes too. In a separate clone or `git worktree` (so your usual
   `build/release` stays keyless; the key only reaches CMake on a fresh configure), after
   `git submodule update --init --recursive`:

   ```powershell
   $env:UMBRIEL_T3K_PUBLISHABLE_KEY = 'pk_dummy'
   ./build.ps1 -Test; ./tools/pluginval.ps1; ./tools/clap-validator.ps1
   Remove-Item Env:UMBRIEL_T3K_PUBLISHABLE_KEY
   ```

   Leave the secret unset until this has passed; a tag without it releases with TONE3000 "not configured".
8. **Smoke test on a clean machine or VM** (Windows 10 or 11 x64 with AVX2, never the development machine): download
   the draft's assets and check them against `SHA256SUMS.txt`; run the installer (expect the SmartScreen warning:
   "More info", "Run anyway"); check the licence page and the component choices; open the standalone from the Start
   menu, pick an interface, play; load the VST3 and the CLAP in a DAW (REAPER at least) and reopen a saved project;
   install the previous release first and upgrade over it (one entry in Installed apps, rigs and settings kept);
   uninstall (the plugin files and the app folder go, `%APPDATA%\Umbriel Audio\Umbriel Bass` stays). Also unzip the
   zip and do a manual install once.
9. **Publish.** First check that every job in the tag's CI run is green (the draft only exists if they were, but a
   re-run or a manually edited draft can hide that). Edit the draft if needed and publish it. Pre-releases (0.x) stay
   marked as such.
10. **Website.** The site's Download keys link straight to the installer of one version, so they only work once
    that release is published. After publishing, change every `/releases/download/v<version>/` URL in
    `site/index.html` (the tag, the file names and the version in the sentence under the keys) to the new version,
    check each link downloads, then commit and push: a push to `main` that touches `site/` publishes the site.
    The site can't use GitHub's `/releases/latest` address, because that skips pre-releases.

## Pending

- **Code signing (decision D8):** the builds are unsigned until SignPath (free for open-source projects; needs the
  repository and releases public) is set up. Until then Windows SmartScreen shows "Windows protected your PC", and the
  docs tell players to choose "More info" and "Run anyway". Signing will slot in between the Windows job's build and
  packaging steps (binaries, then the installer).
- **macOS** (AU/VST3/CLAP, Developer ID signing and notarisation) and **Linux** release builds are not part of the
  release workflow yet.
