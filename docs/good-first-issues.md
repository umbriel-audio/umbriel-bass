# Good first issues

Well-scoped tasks for a first contribution. Each one comes from a "Still to come" or "Known limit" item in the
[feature registry](features/README.md), so it's wanted and its intended behaviour is written down. Read
[CONTRIBUTING.md](../CONTRIBUTING.md) first (gates, tests that can fail, DCO sign-off), and say in an issue which task
you're taking so two people don't do the same one.

Sizes: **S** about a day, **M** a few days, for someone new to the code base. Anything that touches the audio thread
follows [the real-time rules](../CONTRIBUTING.md#the-real-time-rules) and needs a test.

| # | Task | Area | Size |
|---|---|---|---|
| 1 | [An "edited" mark on the Env filter's Sound](#1-an-edited-mark-on-the-env-filters-sound) | UI | M |
| 2 | [Typing a Rotate or Fine delay value switches it to Manual](#2-typing-a-rotate-or-fine-delay-value-switches-it-to-manual) | UI | S |
| 3 | [First-run trim meter before the profile's calibration gain](#3-first-run-trim-meter-before-the-profiles-calibration-gain) | UI, setup | S |
| 4 | [A control for Translate's low corner](#4-a-control-for-translates-low-corner) | Parameters, UI | M |

## 1. An "edited" mark on the Env filter's Sound

- **What:** after you pick a Sound and then move one of its knobs, the Sound label should show it has been edited (for
  example "Funk *"), like a rig's name does ([Envelope filter](features/envelope-filter.md), "Still to come").
- **Where:** the Sound keys on the Env filter page (`soundKeys` in `Source/ui/pages/EnvFilterPage.cpp`, drawn by
  `ChoiceKeys` in `Source/ui/pages/Pages.cpp`); the values a Sound loads are in
  `UmbrielProcessor::applyEnvelopeSound` (`Source/PluginProcessor.cpp`). Compare the knobs with the Sound's values
  on the message thread; nothing here touches the audio thread.
- **Test:** a UI test that picks Funk, checks there's no mark, moves Sweep, checks the mark, picks Funk again and
  checks it's gone. Host automation of `envSound` changes only the label, so cover that case too. Run one category
  with `./build.ps1 -Test -Category Pages` (an unknown category lists the valid names).
- **Size:** M.

## 2. Typing a Rotate or Fine delay value switches it to Manual

- **What:** grabbing the Rotate or Fine delay knob (mouse or arrow keys) while it's on Auto switches it to Manual from
  the auto value; typing a value into its text box doesn't ([Split amp](features/split-amp.md), "Known limits").
  Typing should behave like grabbing.
- **Where:** `BoundControl::onKnobPress` in `Source/ui/BoundControl.cpp`, and the loop in the `MainPanel` constructor
  that sets it for `ids::alignRotate` and `ids::alignDelay`.
- **Test:** extend the Manual-takeover tests in `Tests/AutoAlignTests.cpp`: type a value while Auto, check the Auto
  toggle is off and the typed value plays.
- **Size:** S.

## 3. First-run trim meter before the profile's calibration gain

- **What:** when you run **Settings > Set up Umbriel...** again with a bass profile selected, the trim step's meter
  reads after that profile's calibration gain, so its guidance reflects the profile, not the raw input
  ([First-run setup](features/first-run.md), "Known limit").
- **Where:** the trim-step meter in `Source/ui/FirstRunWizard.cpp` and the reading it polls through `UiModel`
  (`Source/ui/UiModel.cpp`). The processor needs a pre-calibration input level the editor can poll (an atomic, like
  the existing meters).
- **Test:** in `Tests/FirstRunTests.cpp`, select a profile with a large calibration gain, feed a known level and check
  the trim step's reading matches the input, not the gained signal.
- **Size:** S.

## 4. A control for Translate's low corner

- **What:** Translate's harmonic range has a fixed low corner of 120 Hz; the block already supports 60-400 Hz
  ([Translate](features/translate.md), "Still to come").
- **Where:** `setRange()` in `Source/dsp/Translate.h`; parameters in `Source/state/ParamIds.h` (append only: IDs are
  never renamed or reused), wiring in `Source/PluginProcessor.cpp`, and a knob on the Translate page
  (`Source/ui/pages/TranslatePage.cpp`; every parameter needs exactly one bound control, on a page).
- **Test:** update the parameter-registry snapshot test deliberately, check old sessions load with 120 Hz (bit-identical
  output), and add a `Tests/TranslateTests.cpp` case that moving the corner moves the harmonics.
- **Size:** M.
