# Good first issues

Well-scoped tasks for a first contribution. Each one comes from a "Still to come" or "Known limit" item in the
[feature registry](features/README.md), so it's wanted and its intended behaviour is written down. Read
[CONTRIBUTING.md](../CONTRIBUTING.md) first (gates, tests that can fail, DCO sign-off), and say in an issue which task
you're taking so two people don't do the same one.

Sizes: **S** about a day, **M** a few days, for someone new to the code base. Anything that touches the audio thread
follows [the real-time rules](../CONTRIBUTING.md#the-real-time-rules) and needs a test.

| # | Task | Area | Size |
|---|---|---|---|
| 1 | [Env filter in signal order for Tab](#1-env-filter-in-signal-order-for-tab) | UI, accessibility | S |
| 2 | [An "edited" mark on the Env filter's Sound](#2-an-edited-mark-on-the-env-filters-sound) | UI | M |
| 3 | [Typing a Rotate or Fine delay value switches it to Manual](#3-typing-a-rotate-or-fine-delay-value-switches-it-to-manual) | UI | S |
| 4 | [Live response curve for the Bass EQ](#4-live-response-curve-for-the-bass-eq) | UI | M |
| 5 | [First-run trim meter before the profile's calibration gain](#5-first-run-trim-meter-before-the-profiles-calibration-gain) | UI, setup | S |
| 6 | [Envelope filter entry in the CPU benchmark](#6-envelope-filter-entry-in-the-cpu-benchmark) | Tests, tooling | S |
| 7 | [Shipped-VST3 test with the envelope filter on](#7-shipped-vst3-test-with-the-envelope-filter-on) | Tests | M |
| 8 | [Envelope filter "no clicks" test](#8-envelope-filter-no-clicks-test) | Tests, DSP | M |
| 9 | [Envelope filter "split common-mode" test](#9-envelope-filter-split-common-mode-test) | Tests, DSP | M |
| 10 | [A control for Translate's low corner](#10-a-control-for-translates-low-corner) | Parameters, UI | M |
| 11 | [TONE3000 over HTTPS on Linux](#11-tone3000-over-https-on-linux) | Build | M |

## 1. Env filter in signal order for Tab

- **What:** the Env filter module is reached by Tab after Output; it should come where it sits in the signal, after
  Comp and before Split ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** the focus-order loop at the end of the `MainPanel` constructor in `Source/ui/MainPanel.cpp`.
- **Test:** extend "Tab visits every control, in signal order..." in `Tests/AccessibilityTests.cpp` so it checks the
  Env filter's controls between Comp and Split (and Extras after EQ). Run `./build.ps1 -Test -Category Accessibility`
  (an unknown category lists the valid names).
- **Size:** S.

## 2. An "edited" mark on the Env filter's Sound

- **What:** after you pick a Sound and then move one of its knobs, the Sound label should show it has been edited (for
  example "Funk *"), like a rig's name does ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** the Sound control in `Source/ui/MainPanel.cpp` (`ids::envSound`); the values a Sound loads are in
  `UmbrielProcessor::applyEnvelopeSound` (`Source/PluginProcessor.cpp`). Compare the knobs with the Sound's values
  on the message thread; nothing here touches the audio thread.
- **Test:** a UI test that picks Funk, checks there's no mark, moves Sweep, checks the mark, picks Funk again and
  checks it's gone. Host automation of `envSound` changes only the label, so cover that case too.
- **Size:** M.

## 3. Typing a Rotate or Fine delay value switches it to Manual

- **What:** grabbing the Rotate or Fine delay knob (mouse or arrow keys) while it's on Auto switches it to Manual from
  the auto value; typing a value into its text box doesn't ([Split amp](features/split-amp.md), "Known limits").
  Typing should behave like grabbing.
- **Where:** `BoundControl::onKnobPress` in `Source/ui/BoundControl.cpp`, and the loop in the `MainPanel` constructor
  that sets it for `ids::alignRotate` and `ids::alignDelay`.
- **Test:** extend the Manual-takeover tests in `Tests/AutoAlignTests.cpp`: type a value while Auto, check the Auto
  toggle is off and the typed value plays.
- **Size:** S.

## 4. Live response curve for the Bass EQ

- **What:** a small curve in the EQ module that shows the EQ's response as you turn the knobs
  ([Bass EQ](features/bass-eq.md): "The live response curve comes with the designed UI").
- **Where:** `responseCurveDb()` in `Source/dsp/BassEq.h` already returns the exact response for a set of settings (on
  the message thread). Draw it in a new cell of the EQ module in `Source/ui/MainPanel.cpp`, using the theme tokens in
  `Source/ui/Theme.h`.
- **Test:** a UI test that a Bass boost raises the curve's low end and the EQ switch flattens it; check the editor
  still lays out at 75 % and 200 % size.
- **Size:** M.

## 5. First-run trim meter before the profile's calibration gain

- **What:** when you run **Settings > Set up Umbriel...** again with a bass profile selected, the trim step's meter
  reads after that profile's calibration gain, so its guidance reflects the profile, not the raw input
  ([First-run setup](features/first-run.md), "Known limit").
- **Where:** the trim-step meter in `Source/ui/FirstRunWizard.cpp` and the reading it polls through `UiModel`
  (`Source/ui/UiModel.cpp`). The processor needs a pre-calibration input level the editor can poll (an atomic, like
  the existing meters).
- **Test:** in `Tests/FirstRunTests.cpp`, select a profile with a large calibration gain, feed a known level and check
  the trim step's reading matches the input, not the gained signal.
- **Size:** S.

## 6. Envelope filter entry in the CPU benchmark

- **What:** `UmbrielBassBench` measures the NAM capture's CPU only; add the envelope filter so its cost is a number
  builds can be compared on ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** `Tests/UmbrielBassBench.cpp`; the filter is `Source/dsp/EnvelopeFilter.h`.
- **Test:** `./build.ps1 -Bench` prints the new line (the bench is not a gate). Put the measured number in the
  pull request.
- **Size:** S.

## 7. Shipped-VST3 test with the envelope filter on

- **What:** the session-restore harness that hosts the built `Umbriel Bass.vst3` should also cover a session with the
  envelope filter on ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** "Shipped VST3 restores a session with an A2 model and matches in-process output" in
  `Tests/UmbrielBassTests.cpp`.
- **Test:** the new case must fail when the filter is off in the hosted copy but on in-process (try it and quote the
  failure in the pull request).
- **Size:** M.

## 8. Envelope filter "no clicks" test

- **What:** prove the filter stays click-free at its most extreme settings: Fast envelope, Sweep 5 octaves, high
  resonance, on a DI, plus Cutoff automated from 30 Hz to 12 kHz in 10 ms; the residual against a per-sample-exact
  reference should stay at or below -60 dB ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** `Tests/EnvelopeFilterTests.cpp`; the filter is `Source/dsp/EnvelopeFilter.h`. Test helpers are in
  `Tests/TestSignals.h` and `Tests/TestDsp.h`.
- **Test:** the test itself; mutation-check it (for example, remove the knob smoothing and confirm it fails).
- **Size:** M.

## 9. Envelope filter "split common-mode" test

- **What:** the filter sits before the split, so both bands hear it. With an identity capture, Split mode and a fixed
  cutoff, the output should equal the filter's own response within ±0.2 dB
  ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** `Tests/EnvelopeFilterTests.cpp` (or `Tests/SplitTests.cpp`), driving the real processor.
- **Test:** the test itself, with a precondition check that the capture loaded and Split mode is active.
- **Size:** M.

## 10. A control for Translate's low corner

- **What:** Translate's harmonic range has a fixed low corner of 120 Hz; the block already supports 60-400 Hz
  ([Translate](features/translate.md), "Still to come").
- **Where:** `setRange()` in `Source/dsp/Translate.h`; parameters in `Source/state/ParamIds.h` (append only: IDs are
  never renamed or reused), wiring in `Source/PluginProcessor.cpp`, and a knob in the Translate Advanced drawer in
  `Source/ui/MainPanel.cpp`.
- **Test:** update the parameter-registry snapshot test deliberately, check old sessions load with 120 Hz (bit-identical
  output), and add a `Tests/TranslateTests.cpp` case that moving the corner moves the harmonics.
- **Size:** M.

## 11. TONE3000 over HTTPS on Linux

- **What:** TONE3000 needs HTTPS, which on Linux needs libcurl; the build sets `JUCE_USE_CURL=0` everywhere
  ([TONE3000 browse](features/tone3000.md), "Pending"). Enable it for Linux builds only.
- **Where:** the `JUCE_USE_CURL=0` definitions in `CMakeLists.txt`, and the Linux package list in
  `.github/workflows/ci.yml`.
- **Test:** the Linux build and the `Tone3000` test category still pass (they use a scripted transport, no network);
  Windows builds are unchanged.
- **Size:** M.
