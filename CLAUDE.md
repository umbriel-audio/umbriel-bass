# Umbriel Bass — guidance for AI coding agents (Claude Code etc.)

Umbriel Bass, by Umbriel Audio: a bass amp-modeling plugin (VST3 + Standalone) built with JUCE 9 on
NeuralAmpModelerCore (NAM), including A2 models with Full/Lite sizes. Open source (AGPL-3.0-or-later). Human contributors: see
`CONTRIBUTING.md`.

**Start here:** if a local `BUILD-STATE.md` exists (untracked working notes), read it for current state and next action.

## Layout

- `Source/NamModel.*` — wraps one `nam::DSP` (.nam model or .wav IR): loading, resampling to the model rate, Full/Lite.
- `Source/RealtimeResampler.h` — audio-thread-safe wrapper over AudioDSPTools' Lanczos resampler (host ⟷ model rate):
  validates everything in `prepare()`, measures its own latency there, never throws/prints/allocates in `process()`.
- `Source/IPlugResampler.h` — include shim so the iPlug2-derived Lanczos header builds under JUCE.
- `Source/engine/` — `Engine` (fixed 48 kHz internal rate behind one boundary resampler pair), `ModelSlot` (atomic mailbox,
  crossfade, retire queue), the `Block` contract, `AntiAliasFilter`, `SplitPath` (clean/amp bands, True DI).
- `Source/dsp/`, `Source/analysis/` — DSP blocks (crossover, filters, comp, EQ, gate, limiter) and analysis (tuner,
  alignment, calibration).
- `Source/state/` — parameter registry (`ParamIds.h`, snapshot-tested), sessions + migrations, rigs, bass profiles,
  `ModelStore` (content-addressed local copies of loaded models).
- `Source/PluginProcessor.*` — host glue (mono sum, parameters → engine), model loading, state.
- `Source/PluginEditor.*`, `Source/ui/` — native JUCE editor: `UiModel` façade, theme tokens, designed main panel,
  registry-generated Dev panel.
- `Source/standalone/` — custom Standalone app (device memory, autosave + crash recovery); Standalone target only.
- `Tests/` — headless JUCE `UnitTest` suite driving the real processor, one class per category (Model, Audio,
  Realtime, State, Shipped; `UmbrielBassTests <category>` runs one); `AllocationTracker` for real-time safety;
  `UmbrielBassBench` (CPU benchmark, not a gate: `./build.ps1 -Bench`); `UmbrielBassSoak` (soak, lifecycle, perf; nightly
  CI and `./build.ps1 -Soak`, not a gate).
- `tools/pluginval.ps1` — pinned pluginval at strictness 10 against the Release VST3 (CI runs it after the Release tests).
- `THIRD_PARTY_NOTICES.md`, `REUSE.toml`, `LICENSES/` — licence hygiene; update the notices with any dependency change.
- `third_party/NeuralAmpModelerCore` — submodule pinned at v0.6.0. Don't edit it; its `example_models/` feed the tests.

## Gates (all green before any commit)

```powershell
./build.ps1 -Gates     # Release build (plugin, standalone, tests) + Release tests + Debug tests
./build.ps1            # Release build only;  ./build.ps1 -Test  adds the Release tests
./tools/pluginval.ps1; ./tools/clap-validator.ps1   # before committing a batch (CI runs them only on demand)
```

`build.ps1` loads the MSVC x64 environment via `vswhere` + `vcvars64.bat` and builds with CMake + Ninja into
`build/release` and `build/debug`, using Visual Studio's bundled CMake/Ninja. Debug tests matter: on Windows only they
catch `malloc` (e.g. Eigen) in the real-time allocation test.
**CI is on demand** while the repo is private (Actions minutes are limited): run it once per batch after the commit
(Actions tab or `gh workflow run ci.yml`). It runs clang + ASan/UBSan and RTSan on Linux over the whole suite (RTSan
catches `malloc` in every real-time context) and REUSE; the Windows job (Release tests, pluginval, clap-validator) is
opt-in (`-f windows=true`) and runs for release tags. The nightly soak is manual too.
Don't use the Visual Studio generator directly: while VS is flagged "reboot required", CMake can't find the
instance, and JUCE's `juceaide` sub-build can't be pointed at it.
Don't skip, weaken or delete tests to get green. A gate failing for an unrelated reason → stop and ask the maintainer.

## Real-time invariants (audio thread = `processBlock`)

| Invariant | Enforced by | Proven by |
|---|---|---|
| No heap allocation or free on the audio thread | Models fully prepared off-thread; swaps only move pointers (per-slot `std::atomic` mailbox); old instances go to a fixed-capacity lock-free retire queue that the message thread reaps; queue full → the slot holds the pointer and retries | "Audio thread does not allocate" + Engine swap tests, "Retire queue full" (Debug catches malloc too); tracker self-test proves it can fail |
| Audio thread never blocks or drops audio on a swap | Swaps are lock-free and crossfaded (30 ms, both instances running); the only try-lock guards `prepareToPlay` against a misbehaving host | "Swaps crossfade: no click, no silent block", "Swaps from another thread never silence the output" (capture full-range via a test seam) and their shipped split-path twins "Split path: capture swaps crossfade…", "Split path: swaps from another thread…" + code review |
| No `Reset`/`prepare`/`SetSlimmableSize` on the audio thread | Quality changes go through `syncQualityToModel()` on a timer, which builds a fresh instance at the other size and crossfades to it (the live instance is never touched); loads run on the message thread | Code review + allocation test |
| Arbitrary host block sizes are safe | `processBlock` chunks to the prepared block size | "irregular and oversized host blocks" + bit-identical chunking tests |
| The shipped binary behaves like the tested code | Format targets link NAM objects directly | "Shipped VST3" test hosts `Umbriel Bass.vst3`, restores a session, compares audio |
| Host rate ≠ model rate still sounds right | `Engine` runs at 48 kHz behind one boundary resampler pair (bypassed at 48 kHz) with an anti-alias FIR wherever decimation could fold into the 0–20 kHz band; only a non-48 kHz model resamples itself (`NamModel`) | "Resamples at 44.1 kHz" test + "Boundary downsampling doesn't alias" |
| Reported latency is constant per host rate (PDC) | Depends only on (host rate, engine rate), set in `prepareToPlay`; only a model trained at another rate adds its own resampler delay | "Latency is known at prepareToPlay and doesn't change…" + "Latency truth" tests |
| Reported latency is the real delay | `RealtimeResampler` measures its delay in `prepare()`; the processor reports it | "Latency truth" tests: 5 host rates × 5 block sizes, ±1 sample, mutation-checked; on the split path "Latency: unchanged by every split parameter…" and "True DI lines up with the reported latency…" |

Anything touching `processBlock`, `Engine`/`ModelSlot`, `NamModel::process`, or model swapping is high risk: add or extend a test for it.
Tests must fail when their precondition is missing (e.g. a model didn't load); a test that passes with nothing
loaded proves nothing.

**NAM linkage:** NAM registers architectures via static initialisers, which the linker drops from static
libraries. So `nam_core` is an OBJECT library linked into each *final* binary (`UmbrielBass_VST3`,
`UmbrielBass_Standalone`, `UmbrielBassTests`), while JUCE's static `UmbrielBass` SharedCode target gets only
`nam_headers`. Linking `nam_core` into `UmbrielBass` silently breaks model loading in the shipped plugin while unit
tests still pass. The "Shipped VST3" test hosts the real binary to catch this (mutation-checked).
Upstream hazard: NAM's `SlimmableWavenet` frees the old network inside `process()` (audio thread) when switching
sizes, and races with `SetSlimmableSize`. So `NamModel::getSlimmable()` only exposes `ContainerModel` (the A2 file
format); other slimmable models play at full size. Guarded by the "Non-A2 slimmable models" test, which was
mutation-checked (216 audio-thread heap operations without the guard).

## Process

Scale process to risk; keep these gates regardless of change size: confirm intent → check NAM/JUCE source before
claiming behavior → implement → tests for every changed invariant → gates → an independent review for anything that
touches the audio thread.

- Commit or push only when the maintainer explicitly says so.
- Work spanning sessions: keep a local `BUILD-STATE.md` current (rewritten in place, ≤ 20 KB; it is git-ignored).
- Audio-specific risk escalators: real-time thread safety, latency reporting, sample-rate handling, host compatibility.
- Feature closeout: a node isn't done until its `docs/features/` file (sections it changed, dated changelog line with
  commit hash, status, last-verified) and its index line in `docs/features/README.md` are updated.
- Acceptance includes listening: passing tests don't prove a bass sounds right. Ask the maintainer to A/B by ear for tone changes.

## Code style

Match the existing JUCE style: 4-space indent, braces on their own line, `camelCase` members without prefixes,
`juce::` qualified names, short comments only where the reason isn't obvious.
