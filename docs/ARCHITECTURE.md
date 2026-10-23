# Architecture

How Umbriel Bass is put together today: the signal path, which thread does what, the real-time rules, where the
code lives and which tests prove what. It describes the code as it is, not plans. When a change moves any of this,
update this file in the same pull request.

The real-time invariants themselves (what is guaranteed, how, and which test proves it) live in one place:
[the invariants table in CLAUDE.md](../CLAUDE.md#real-time-invariants-audio-thread--processblock). This file links to
it rather than repeating it.

## Signal flow

```
host in (mono or stereo)
  -> sum to mono                                  UmbrielProcessor::processBlock, in chunks of the prepared block size
  -> boundary resampler: host rate -> 48 kHz      engine::Engine (bypassed when the host runs at 48 kHz)
       -> input gain                              GainBlock, 20 ms ramps
       -> amp slot                                ModelSlot: NAM capture (.nam) + loudness normalisation gain
       -> cab slot                                ModelSlot: cab IR (.wav), can be switched off
       -> output gain                             GainBlock, 20 ms ramps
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
- **Latency.** The reported latency is the boundary pair's measured delay, so it depends only on the host rate and
  is known in `prepareToPlay`. The one exception: a model trained at a rate other than 48 kHz resamples itself
  inside `NamModel`, and its measured delay is added (`Engine::getLatencySamples`). Loading an IR never changes it.
- **Normalisation.** Each amp instance carries a gain that brings the capture's stated loudness to -18 dB (the
  reference the official NAM plugin uses). The Normalize parameter ramps how much of that gain applies. The cab
  slot isn't normalised.
- **What isn't in the path yet.** The DSP block library (`Source/dsp/`: crossover, filters, phase alignment,
  compressor, bass EQ, gate, output limiter and NaN guard) and the tuner and alignment utility (`Source/analysis/`)
  are built and tested in isolation but not wired into the `Engine`. The processor and engine don't include them.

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
   (`Engine::reapRetired()`, called from the processor's 10 Hz timer and before every load or clear).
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
| **Audio** (`processBlock`) | `Engine::process`, the gain blocks, active and fading slot instances, mailbox pickup, retire-queue push | No heap allocation or free, no blocking locks, no I/O, no exceptions, no `juce::String`/`ValueTree`. Parameters are read from APVTS raw-value atomics. The only lock is a `SpinLock` try-lock that keeps a misbehaving host out while `prepareToPlay` runs; on contention the block is cleared, never waited on. Host blocks larger than the prepared size are processed in chunks. |
| **Loader** | No separate loader thread exists yet. Loading, parsing, `NamModel::prepare()` and the Full/Lite reload run on the message thread (below). | Whatever thread does this work must never be the audio thread; the result reaches the audio thread only through a slot's mailbox. |
| **Message** | The editor (file choosers call `loadFile()`), `loadFile`/`loadModel`/`clear`, the 10 Hz timer (`syncQualityToModel()` and retire-queue reaping), state save and restore (`getStateInformation`/`setStateInformation`, which some hosts call from their own state thread), `prepareToPlay` | May allocate, parse and read files. A `std::mutex` (`loadMutex`) serialises this work; the audio thread never touches it. Restoring a session loads its models synchronously from local disk. |
| **Analysis** | No analysis thread runs yet. The tuner (`Source/analysis/Tuner`, not yet wired) defines the contract: the audio thread calls `pushSamples()` into a `juce::AbstractFifo`, and one consumer thread (a worker or a message-thread timer) calls `analyse()`. The alignment utility (`Source/analysis/Alignment`) is offline only. | `pushSamples()` never allocates, locks or waits: when the FIFO is full the rest is dropped and counted. Only one thread may call `analyse()`. The alignment utility allocates freely and must never run on the audio thread. |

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

## Code layout

| Path | What's there |
|---|---|
| `Source/PluginProcessor.*` | Host glue: buses (mono or stereo in and out), mono sum, parameters to engine, model loading, Full/Lite timer, session state. |
| `Source/PluginEditor.*` | The UI. |
| `Source/NamModel.*` | Wraps one `nam::DSP` (a `.nam` model or a `.wav` IR): loading, resampling to the model's training rate when it isn't 48 kHz, Full/Lite for A2 models. |
| `Source/RealtimeResampler.h`, `Source/IPlugResampler.h` | The audio-thread-safe Lanczos resampler pair, and the include shim that lets the iPlug2-derived resampler header build under JUCE. |
| `Source/engine/` | `Engine` (48 kHz chain behind the boundary resampler), `ModelSlot` (mailbox, crossfade), `RetireQueue`, the `Block` concept and `EngineSpec`, `GainBlock`, `AntiAliasFilter`. |
| `Source/dsp/` | The DSP block library: pure DSP with no processor or plugin types, so each block is unit-testable on its own. `DspCore.h` (shared TPT/SVF kernels and the block contract), `Crossover.h`, `Filters.h`, `Alignment.h` (fractional delay, polarity, allpasses), `Compressor.h`, `BassEq.h`, `Gate.h`, `Safety.h` (output limiter, NaN guard). Header-only. |
| `Source/analysis/` | Work that reads the audio but doesn't shape it: `Tuner` (YIN pitch detector, adapted from TONE3000's MIT `TunerDetector`), `Alignment` (offline probe and phase fit that produces coefficients for `dsp/Alignment.h`). |
| `Source/state/` | `ParamIds.h` (the one registry of host-visible parameters; IDs are never renamed, removed or reused), `SessionState` (the saved-session schema, its version and migrations, model references by path and SHA-256), `Rig` (shareable JSON presets that reference models by hash and never carry model bytes). |
| `Tests/` | The headless test suite (below), `AllocationTracker`, shared test signals and helpers, `UmbrielBassBench` (CPU benchmark, not a gate), `fixtures/state/` (saved-session fixtures and the parameter-registry snapshot). |
| `tools/` | `pluginval.ps1` and `clap-validator.ps1` (pinned validators that CI runs), `patches/` (the patch applied to clap-juce-extensions). |
| `third_party/NeuralAmpModelerCore` | NAM Core submodule, pinned. Not edited here; its `example_models/` feed the tests. |

## Tests and what they prove

The suite is one headless console app, `UmbrielBassTests`, built from `Tests/*.cpp` with JUCE's `UnitTest`. It uses
NAM Core's bundled example models, so it needs no audio hardware or downloads. `./build.ps1 -Gates` runs it in
Release and Debug; `./build.ps1 -Test -Category <name>` runs one category.

| Category | File | Proves |
|---|---|---|
| Model | `UmbrielBassTests.cpp` | A2 and A1 models load (A2 as slimmable at 48 kHz); a bad file is rejected and the current model keeps playing. |
| Audio | `UmbrielBassTests.cpp`, `LatencyTests.cpp` | Processing at 48 kHz and resampling at 44.1 kHz; irregular and oversized host blocks; chunked blocks are bit-identical to steady ones; Full and Lite differ; normalisation. "Latency truth": the reported latency equals the measured delay at every host rate and block size, and the resampler never underruns or prints. |
| Realtime | `UmbrielBassTests.cpp` | "Audio thread does not allocate (incl. Full -> Lite switch)", with a tracker self-test that proves it can fail; non-A2 slimmable models don't offer Full/Lite, because their size switch frees memory on the audio thread. |
| Engine | `EngineTests.cpp` | Latency is known at `prepareToPlay` and doesn't change when a 48 kHz model or any IR loads; boundary downsampling doesn't alias; swaps crossfade with no silent block and no allocation; swaps from another thread never silence the output; a full retire queue never frees on the audio thread; Full/Lite crossfades between two prepared A2 instances. |
| State | `UmbrielBassTests.cpp`, `StateV1Tests.cpp` | Session round-trips; the parameter registry matches its checked-in snapshot; old-schema fixtures, missing and failing files, unknown future schemas and corrupt blobs; Rig JSON. |
| Shipped | `UmbrielBassTests.cpp`, `ClapTests.cpp`, `AsioTests.cpp` | The built `Umbriel Bass.vst3` and `Umbriel Bass.clap` are hosted the way a DAW would, restore a session with an A2 model and match the in-process output (this catches the NAM linkage problem); the Standalone contains the ASIO backend. |
| Dsp, Compressor, BassEq, Gate | `DspTests.cpp`, `CompressorTests.cpp`, `BassEqTests.cpp`, `GateTests.cpp` | Each block against its closed form, click-free parameter changes, bit-identical output for host blocks of 1/17/64/4096 samples, NaN/Inf settings ignored, denormal tails flushed, and `process()` and setters don't allocate. |
| Tuner | `TunerTests.cpp` | Accuracy from A0 up, octave-error resistance, the audio-thread push doesn't allocate, and FIFO overflow drops and counts. |
| Alignment | `AlignmentTests.cpp` | Known phase paths recovered, level-dependent and noisy paths flagged, deterministic output, and the full fit's run time. |

How the real-time rules are checked:

- **Allocation tracker** (`Tests/AllocationTracker`). Counts heap operations on the calling thread between
  `begin()` and `end()`. In MSVC Debug it hooks the CRT debug heap, so it also catches `malloc` inside Eigen; in
  other builds it replaces global `operator new`/`delete`. This is why the gates run the Debug tests too.
- **RealtimeSanitizer and ASan/UBSan** (Linux CI, clang). The whole suite runs under ASan + UBSan and under RTSan;
  in the RTSan build every tracked section is a real-time context, so a `malloc`, `free` or blocking call aborts
  with a stack trace. CI first runs a deliberate violation that RTSan must catch.
- **Validators.** CI runs pluginval at strictness 10 against the VST3 and clap-validator against the CLAP.
- **Code review.** "The audio thread never blocks" is a rule about what the code calls, so it is checked by review
  (and by RTSan where it can see it).

A test must fail when its precondition is missing: assert that the model loaded rather than letting a test pass
with nothing to test. Regression tests for audio-thread behaviour are mutation-checked (the bug is reintroduced
and the test must fail).
