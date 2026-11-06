# Architecture

How Umbriel Bass is put together today: the signal path, which thread does what, the real-time rules, the editor,
where the code lives and which tests prove what. It describes the code as it is, not plans. When a change moves any of
this, update this file in the same pull request.

The real-time invariants themselves (what is guaranteed, how, and which test proves it) live in one place:
[the invariants table in CLAUDE.md](../CLAUDE.md#real-time-invariants-audio-thread--processblock). This file links to
it rather than repeating it.

## Signal flow

Every DSP block in `Source/dsp/` is wired into the `Engine`. The authoritative description is the comment at the top
of `Source/engine/Engine.h`; in short:

```
host in (mono or stereo)
  -> sum to mono                                UmbrielProcessor::processBlock, in chunks of the prepared block size
  -> boundary resampler: host rate -> 48 kHz    engine::Engine (bypassed when the host runs at 48 kHz)
     -> Input trim -> calibration gain (bass profile) -> Sub HPF -> DC block
        [taps, pre-compression: tuner FIFO, gate detector, sonar FIFO, envelope-filter detector; calibration recorder]
     -> Comp                                    dsp/Compressor.h (off in a fresh instance)
     -> Envelope filter                         dsp/EnvelopeFilter.h, full range, before the split
     -> SPLIT PATH                              engine/SplitPath.h; every path always runs, the Mode sets their weights
          DI:    full range through the crossover's allpass (phase-matched to the band sum)
          CLEAN: LR low-pass at Split (Blend: full range + Clean LPF) -> Low Glue -> Align -> Clean level
                 [Translate tap]
          AMP:   LR high-pass at Split (Blend: full range + Amp HPF) -> Grunt/Attack -> Drive
                 -> amp slot (NAM capture) -> [cab slot: High band] -> Fizz LPF -> Align -> Drive compensation
                 -> Amp level
        -> mode weights (Level lock makeup gains ride on them) -> Listen (Solo Clean / Solo Amp)
     -> sum -> [cab slot: Whole rig] -> gate gain -> Bass EQ -> + Translate harmonics (gated) -> X-ray (Listen)
     -> limiter (-1 dBFS) -> NaN guard -> Output gain -> Phone preview -> meters -> Mute / Tuner Mute
  -> boundary resampler: 48 kHz -> host rate
  -> copied to every output channel
```

- **Fixed engine rate.** Everything between the two boundary stages runs at 48 kHz (`Engine::engineRate`),
  whatever the host rate. At 48 kHz the boundary pair is bypassed (`Engine::isResampling()` is false).
- **Boundary resampler.** `RealtimeResampler` (`Source/RealtimeResampler.h`) wraps AudioDSPTools' Lanczos
  resampler (A = 12). Where a decimating stage could fold content into the audio band, an `AntiAliasFilter`
  (linear-phase Kaiser-windowed FIR, flat to 0.42 x the lower rate, 80 dB stop band) runs in front of it.
  `prepare()` validates the settings, allocates, primes the resampler and measures its real delay; `process()`
  never allocates, locks, throws or prints.
- **Latency.** Every chain block is zero-latency, so the reported latency is the boundary pair's measured delay: it
  depends only on the host rate and is known in `prepareToPlay`. The one exception: a model trained at a rate other
  than 48 kHz resamples itself inside `NamModel`, and its measured delay is added (`Engine::getLatencySamples`). The
  gate's gains and the True DI dry path are delayed to line up with it. Loading an IR or moving any parameter never
  changes it.
- **Modes.** Split (both bands), Blend (both full range, a linear mix), Amp (the amp path alone) and DI (the DI path
  alone; the capture keeps running). A mode change crossfades over 40 ms. With no capture, or in Safe DI, every mode
  plays the DI path at unity gain (the stored mode is kept). **Level lock** (`engine/LevelLock`) computes per-mode
  makeup gains off the audio thread by rendering a synthetic bass phrase through a shadow of the capture and cab.
- **Phase alignment.** `engine/AutoAlign` probes a shadow instance of the capture on a worker thread when a capture
  loads, fits a correction for a grid of Splits and both slopes (`analysis/Alignment`), and hands the table to the
  audio thread through a lock-free triple buffer; the split path applies polarity, an allpass and a fine delay, all
  zero-latency. The fit's predicted notch per Split is what the editor shows as "sum health".
- **Bypasses.** Safe DI crossfades to the DI path and bypasses the Comp. True DI crossfades (20 ms) to the signal
  right after the DC block, delayed as the reported latency says; only the limiter, NaN guard, Output and Mute stay.
- **NaN guard.** A non-finite block is muted, every filter state is reset and the slots' models are quarantined (the
  audio thread stops running them without freeing anything); the message thread resets and re-posts them.
- **Normalisation.** Each amp instance carries a gain that brings the capture's stated loudness to -18 dB (the
  reference the official NAM plugin uses). The Normalize parameter ("Level match") ramps how much of that gain
  applies. The cab slot isn't normalised.
- **Runtime-only states.** Listen (Solo Clean, Solo Amp, X-ray) and the Phone preview are set from the editor, never
  saved, and each change crossfades over 20 ms.

### Slots, mailbox, crossfade and retire queue

The amp and cab are each an `engine::ModelSlot`. A slot holds a `SlotInstance`: a fully prepared `NamModel` (or none,
which passes audio through) plus its normalisation gain. Swapping one is lock-free and never allocates or frees on
the audio thread:

1. **Prepare off the audio thread.** The message thread loads the file, calls `NamModel::prepare()` at the engine
   spec (48 kHz, largest engine-rate block) and, for an A2 model, sets its Full/Lite size, all before posting.
2. **Post to the mailbox.** `ModelSlot::post()` exchanges the new instance into a one-deep `std::atomic` mailbox. If
   an earlier instance was still waiting there, the audio thread never saw it, so the message thread deletes it.
3. **Pick up at block start.** When no fade is running and nothing is held, the audio thread exchanges the mailbox
   to null and makes the new instance active.
4. **Crossfade.** For 30 ms (`ModelSlot::fadeSeconds`) both instances run on the same input and are mixed with
   raised-cosine weights that sum to one. CPU doubles for the slot only during the fade. Audio never goes silent
   on a swap.
5. **Retire.** At the end of the fade the outgoing instance is pushed onto a fixed-capacity (8) lock-free
   single-producer/single-consumer `RetireQueue`. The message thread pops and deletes retired instances
   (`Engine::reapRetired()`, called from the processor's 30 Hz timer and before every load or clear).
6. **Queue full.** If the queue has no room, the slot keeps the pointer ("held"), retries every block and takes no
   new swap until it has gone. Nothing is freed on the audio thread, and audio keeps playing.

A Full/Lite change on an A2 model is the same swap: the timer (`syncQualityToModel()`) loads a fresh instance from
the file at the other size and posts it, so the live instance is never touched and NAM's `SetSlimmableSize` never
runs on a model the audio thread is using. If the reload fails, the current size keeps playing and the error is
reported.

`prepareToPlay` runs with audio stopped: `Engine::prepare()` settles any pending swap or fade at once (deleting
directly, since the audio thread isn't running), re-prepares every block for the new rate and block size, and drops
a model that can't run at the new settings rather than letting the exception reach the host.

## Threads

| Thread | Owns / runs | Real-time rules |
|---|---|---|
| **Audio** (`processBlock`) | `Engine::process`: every chain block, the active and fading slot instances, mailbox pickup, retire-queue push, the analysis taps' pushes, the meters and readouts (atomics) | No heap allocation or free, no blocking locks, no I/O, no exceptions, no `juce::String`/`ValueTree`. Parameters are read from APVTS raw-value atomics. The only lock is a `SpinLock` try-lock that keeps a misbehaving host out while `prepareToPlay` runs; on contention the block is cleared, never waited on. Host blocks larger than the prepared size are processed in chunks. |
| **Message** | The editor and its 30 Hz tick; loading files (`loadFile`, rigs, sessions); the processor's 30 Hz timer: retire-queue reaping, poisoned-model reset, `syncQualityToModel()`, the tuner's `analyse()`, Level lock and auto-align scheduling, bass-profile polling, calibration updates; state save and restore (`getStateInformation`/`setStateInformation`, which some hosts call from their own thread); `prepareToPlay` | May allocate, parse and read files. A `std::mutex` (`loadMutex`) serialises this work; the audio thread never touches it. Restoring a session loads its models synchronously from local disk. |
| **Workers** | The auto-align worker (`engine/AutoAlign`, one `std::thread`: probe + fit on a shadow capture), the Level lock renderer (`engine/LevelLock`, one `std::thread`), calibration analysis (`std::async` from the Calibrate dialog and for the LN-low re-measure), and the TONE3000 service's pool of three threads (sign-in, API calls, downloads) | Each works on its own copies (shadow instances, recorded takes) and hands results over lock-free (a triple buffer, an atomic gains hand-off) or through the message thread. None of them ever touches the playing instances. |

The analysis taps are single-producer/single-consumer FIFOs: the audio thread pushes (never allocating, locking or
waiting; when a FIFO is full the rest is dropped and counted) and exactly one consumer reads: the tuner from the
processor's timer, the sonar from the editor's window (`UiModel::readSonar`), the calibration recorder from the
Calibrate dialog.

Headers say which of their functions are real-time safe and which thread may call the rest (for example
`Engine`, `ModelSlot`, `RealtimeResampler`, `NamModel` and `Tuner`; the shared contract for `Source/dsp` blocks is
at the top of `DspCore.h`). The `engine::Block` concept
(`Source/engine/Block.h`) is the contract for engine stages: `prepare(spec)` allocates and runs only while
`process()` can't; `process(io, n)` is in place with `n` at most the prepared block size and is real-time safe;
`reset()` clears signal state without allocating; `latencySamples()` reports the delay the block adds.

## Invariants

See [CLAUDE.md, "Real-time invariants"](../CLAUDE.md#real-time-invariants-audio-thread--processblock) for the table
of what's guaranteed, how it's enforced and which test proves it, and [CLAUDE.md, "NAM linkage"](../CLAUDE.md) for
why `nam_core` is an object library linked into every final binary (VST3, CLAP, Standalone, tests) and why only A2
container models offer Full/Lite.

## The editor (N3)

A native JUCE editor (no web view; see [ui-spike-results.md](ui-spike-results.md) for why). The user-facing tour is
the [user guide](user-guide.md); the feature file is [Editor](features/editor.md).

```
UmbrielEditor (PluginEditor.*)        one 30 Hz tick while on screen: UiModel::poll(), then header + panel refresh
  HeaderBar                           brand lockup, rigs, bass profile + Calibrate, Full / Lite (mirror), Settings, Dev
  MainPanel (or DevPanel)             1440 x 840 under the 60 px header; scaled 75-150 % as a whole
    HeroDisplay                       the window: SonarView, Split line + band handles, Listen, sum health, tuner
    ChainRow                          stations and effect chips (StationTab), mirrors (row/Mirror), lamps, meters
    PageHost                          one page per Station, all created up front, one visible; < > walk the chain
      pages/*Page                     StationPage subclasses: sections of BoundControls, MORE fold, graph
        pages/graphs/*                history, transfer, response, band split, voicing, phone, EQ curve editor
    Footer                            CPU, latency, host rate and block, engine rate, version
```

- **`Contracts.h`** freezes the shared names: the `Station` enum in signal order (Input, Comp, Env filter, Split,
  Amp + Cab, EQ, Translate, Output), `createStationPage()`, and the style hooks (`style::KnobSize`,
  `style::KeyKind`) that components set as properties for the LookAndFeel to read.
- **`UiModel`** is the editor's only door to the processor: parameters by ID (an absent ID renders as a disabled
  placeholder), the readings it polls once per tick (meters, gain reduction, limiter, gate, tuner, NaN flag), the
  readouts (env-filter cutoff, Low Glue reduction, CPU load, latency), slot status and loading, rigs, bass profiles
  and calibration, TONE3000, Listen and the sonar tap. Message thread only.
- **One bound control per parameter.** Every registry parameter has exactly one `BoundControl` (a knob, toggle or
  choice attached to the host parameter): the tuner's Mute and A4 in the window, every other one on its station's
  page. Hidden pages keep theirs, so `MainPanel::getControls()` always reports every parameter. Everything else that
  shows a parameter (the chain row's knobs and keys, the window's handles, the header's Full / Lite, the EQ curve's
  points) is a **mirror**: it reads and writes by ID with one host gesture per drag, click or key and follows
  automation. A test fails if any parameter has no bound control or more than one.
- **Idle cost.** Only the shown page refreshes (from its own UI timer, stopped while hidden); the sonar runs its own
  frame timer, capped at 30 fps and stopped when not showing; widgets repaint only when what they show changes. The
  editor uses JUCE's software renderer.
- **Look.** Colours are tokens (`Theme.h`: N3 dark, silver light) read by one `ThemeLookAndFeel`; the brand marks are
  in `Brand.*`. Theme and window size are saved in `UiSettings` (a file of its own), never in sessions.
- **Overlays.** The Calibrate dialog (`CalibrationDialog` over `CalibrationFlow`), the rig browser, the TONE3000
  dialog (`Tone3000Dialog` over `Tone3000Flow`) and the first-run setup (`FirstRunWizard`) open over the editor.

## Code layout

| Path | What's there |
|---|---|
| `Source/PluginProcessor.*` | Host glue: buses (mono or stereo in and out), mono sum, parameters to engine, model loading, Full/Lite, Level lock and auto-align scheduling, bass profiles and calibration, rigs, TONE3000 details, session state, readouts. |
| `Source/PluginEditor.*` | The editor shell: header + main panel or Dev panel, scaling, theme, the 30 Hz tick. |
| `Source/ui/` | The N3 editor (above): `Contracts.h`, `UiModel`, `HeaderBar`, `HeroDisplay` + `Sonar`, `MainPanel`, `ChainRow` + `row/Mirror`, `PageHost`, `pages/` (+ `pages/graphs/`), `BoundControl`, `Widgets` (slot cards, meters, lamps), `Theme.h` + `ThemeLookAndFeel`, `Brand`, `DevPanel`, the dialogs, `UiSettings`. |
| `Source/NamModel.*` | Wraps one `nam::DSP` (a `.nam` model or a `.wav` IR): loading, resampling to the model's training rate when it isn't 48 kHz, Full/Lite for A2 models. |
| `Source/RealtimeResampler.h`, `Source/IPlugResampler.h` | The audio-thread-safe Lanczos resampler pair, and the include shim that lets the iPlug2-derived resampler header build under JUCE. |
| `Source/engine/` | `Engine` (the 48 kHz chain behind the boundary resampler), `SplitPath` (bands, modes, True DI), `ModelSlot` (mailbox, crossfade), `RetireQueue`, `LevelLock`, `AutoAlign`, `Listen` (X-ray, sonar tap), the `Block` concept and `EngineSpec`, `GainBlock`, `AntiAliasFilter`. |
| `Source/dsp/` | The DSP blocks: pure DSP with no processor or plugin types, so each is unit-testable on its own. `DspCore.h` (shared TPT/SVF kernels and the block contract), `Crossover.h`, `Filters.h`, `ModeFilters.h`, `Alignment.h`, `MatchedDelay.h`, `Compressor.h`, `EnvelopeFilter.h`, `BassEq.h`, `Gate.h`, `Translate.h`, `PhonePreview.h`, `Safety.h` (output limiter, NaN guard). Header-only. |
| `Source/analysis/` | Work that reads the audio but doesn't shape it: `Tuner` (YIN pitch detector, adapted from TONE3000's MIT `TunerDetector`), `Alignment` (probe and phase fit for auto-align), `Calibration` (the loudest-note analysis and recorder). |
| `Source/state/` | `ParamIds.h` (the one registry of host-visible parameters; IDs are never renamed, removed or reused), `SessionState` (the saved-session schema, its version and migrations, model references by path and SHA-256), `Rig` + `RigLibrary` (shareable JSON presets that reference models by hash, the factory rigs and the user's rig folder), `BassProfile` (per-machine profiles), `ModelStore` (content-addressed local copies of loaded models). |
| `Source/net/` | TONE3000: OAuth sign-in with PKCE over a loopback listener, the API client and downloads (`Tone3000Service`, on its own thread pool, `WorkerPool`, whose threads are never force-killed), token storage (`SecureStore`), the host policy and the transport seam tests replace. |
| `Source/standalone/` | The standalone app (Standalone target only): device memory, the input picker, autosave and crash recovery, the title bar. |
| `Source/spike/` | The UI technology spike's test plugins (never shipped). |
| `Tests/` | The headless test suite (below), `AllocationTracker`, shared test signals and helpers, `UmbrielBassBench` (CPU benchmark, not a gate), `UmbrielBassSoak` (soak, lifecycle and perf; not a gate), `fixtures/`. |
| `tools/` | `pluginval.ps1` and `clap-validator.ps1` (pinned validators), `patches/` (the patch applied to clap-juce-extensions). |
| `installer/` | The Inno Setup script for the unsigned Windows installer. |
| `docs/` | User guide (+ `images/`, rendered by the test suite), FAQ, hosts, this file, and the [feature registry](features/README.md). |
| `third_party/NeuralAmpModelerCore` | NAM Core submodule, pinned. Not edited here; its `example_models/` feed the tests. |

## Tests and what they prove

The suite is one headless console app, `UmbrielBassTests`, built from `Tests/*.cpp` with JUCE's `UnitTest`. It drives
the real processor (and the real editor for the UI categories) and uses NAM Core's bundled example models, so it
needs no audio hardware, network or downloads. `./build.ps1 -Gates` runs it in Release and Debug;
`./build.ps1 -Test -Category <name>` runs one category.

| Area | Categories (files) | Proves |
|---|---|---|
| Models | Model, ModelRobustness, ModelStore (`UmbrielBassTests.cpp`, `ModelRobustnessTests.cpp`, `ModelStoreTests.cpp`) | A2 and A1 models load (A2 as slimmable at 48 kHz); damaged files (a fuzz corpus) are refused with a reason and the current model keeps playing; the local store finds moved files. |
| Audio and latency | Audio, Engine, SignalPath (`UmbrielBassTests.cpp`, `LatencyTests.cpp`, `EngineTests.cpp`, `SignalPathTests.cpp`) | Resampling at every host rate; irregular and oversized host blocks are bit-identical to steady ones; "Latency truth": the reported latency equals the measured delay at every host rate and block size; boundary downsampling doesn't alias; swaps crossfade with no silent block; the default signal path. |
| Real-time safety | Realtime (`UmbrielBassTests.cpp`) and the allocation checks in each DSP category | "Audio thread does not allocate" across loads, Full/Lite and every feature, with a tracker self-test that proves it can fail; non-A2 slimmable models don't offer Full/Lite. |
| DSP blocks | Dsp, Compressor, EnvelopeFilter, BassEq, Gate, Translate, Tuner (one file each) | Each block against its closed form, click-free parameter changes, block-size independence, NaN/Inf settings ignored, denormal tails flushed, no allocation. |
| Wiring | Split, Modes, AutoAlign, Alignment, Wiring, Readouts (`SplitTests.cpp`, `ModeTests.cpp`, `AutoAlignTests.cpp`, `AlignmentTests.cpp`, `WiringTests.cpp`, `ReadoutTests.cpp`) | The split path, modes, Level lock, True DI and Safe DI; the phase fit removes a known notch; the envelope filter, Translate, phone preview, Listen and sonar in the engine; the readouts the editor shows. |
| State and setup | State, Rig, BassProfiles, Calibration, CalibrationWiring, FirstRun, VersionFixtures (one file each) | Sessions round-trip and old fixtures restore; the parameter registry matches its snapshot; rigs, bass profiles and calibration; the first-run setup. |
| Editor | Ui, ChainRow, Pages, HeroDisplay, Look, Accessibility (`UiTests.cpp`, `ChainRowTests.cpp`, `PagesTests.cpp`, `HeroDisplayTests.cpp`, `LookTests.cpp`, `AccessibilityTests.cpp`) | Every parameter has exactly one bound control; every station opens its page; mirrors make one host gesture and follow automation; nothing ticks while hidden; the sonar and window; the theme tokens; keyboard order and accessible names. ChainRow also has an opt-in shot mode that renders the editor for the user guide ([docs/images](images/README.md)). |
| Online | Tone3000, Tone3000Ui (`Tone3000Tests.cpp`, `Tone3000UiTests.cpp`) | Sign-in, the API and downloads against a scripted stand-in for the service (no network); the plugin side of TONE3000. |
| Shipped and platform | Shipped, Standalone (`UmbrielBassTests.cpp`, `ClapTests.cpp`, `AsioTests.cpp`, `StandaloneTests.cpp`) | The built `Umbriel Bass.vst3` and `Umbriel Bass.clap` are hosted the way a DAW would, restore a session with an A2 model and match the in-process output (this catches the NAM linkage problem); the Standalone contains the ASIO backend; device memory, autosave and recovery. |

How the real-time rules are checked:

- **Allocation tracker** (`Tests/AllocationTracker`). Counts heap operations on the calling thread between
  `begin()` and `end()`. In MSVC Debug it hooks the CRT debug heap, so it also catches `malloc` inside Eigen; in
  other builds it replaces global `operator new`/`delete`. This is why the gates run the Debug tests too.
- **RealtimeSanitizer and ASan/UBSan** (Linux CI, clang). The whole suite runs under ASan + UBSan and under RTSan;
  in the RTSan build every tracked section is a real-time context, so a `malloc`, `free` or blocking call aborts
  with a stack trace. CI first runs a deliberate violation that RTSan must catch.
- **Validators.** pluginval at strictness 10 against the VST3 and clap-validator against the CLAP (`tools/`; CI runs
  them on demand and for release tags).
- **Code review.** "The audio thread never blocks" is a rule about what the code calls, so it is checked by review
  (and by RTSan where it can see it).

A test must fail when its precondition is missing: assert that the model loaded rather than letting a test pass
with nothing to test. Regression tests for audio-thread behaviour are mutation-checked (the bug is reintroduced
and the test must fail).
