---
id: editor
name: Editor (designed main panel + Dev panel)
status: building
since: 2026-10-29 (uncommitted)
last-verified: 2026-10-29
---

# Editor

## What it does

Opening the plugin shows the designed main panel: one signal line from left to right, Input, the hero display and
Output on top, then Comp, Split, Amp and EQ, with each module's less-used settings in an **Advanced** drawer
underneath. A **Dev panel** button in the header swaps in a plain control for every parameter, so every knob stays
reachable while the designed panel is still growing. Light and dark themes are in **Settings**.

## Why it's built this way

- **Native JUCE, not a web view.** The UI spike measured the web editor at 9-20 % of a core and +162 MB per first
  instance against 5-7 % and about +1 MB for native (see [ui-spike-results.md](../ui-spike-results.md)).
- **Designed panel first, Dev panel one click away.** Peter, 2026-10-29: "perfect" (to the lean: designed panel
  default, dev panel one click away). The Dev panel is generated from the parameter registry, so a parameter added
  later appears there without UI work and nothing is ever unreachable for listening.
- **One door to the processor.** The editor reads and writes only through a small facade (`UiModel`: parameters by
  ID, meters, slot status, quality). Controls bind by parameter ID; an ID the build doesn't have yet renders as a
  disabled placeholder and lights up on its own once the parameter exists, so the split-amp controls are already in
  place.
- **Tokens, not hard-coded colours.** Every colour comes from one of two token tables (warm stone + brass, light and
  dark) read by one LookAndFeel; a skin replaces the tables. No logo or brand assets yet.
- **An idle editor costs nothing.** One 30 Hz timer drives the readouts, runs only while the editor is on screen and
  repaints a widget only when what it shows changes. The editor uses JUCE's software renderer: in the spike, JUCE 9's
  Direct2D renderer cost a full core on the development machine.

## How it works

- **Header:** Rig prev/next/save and Bass profile (placeholders until rigs and calibration are wired in) · Quality
  Full/Lite (live; enabled only for A2 captures, with the reason shown when a switch failed) · Settings (Light/Dark
  theme) · Dev panel toggle.
- **Input:** Trim + meter, Calibrate (placeholder). Drawer: Sub HPF.
- **Hero display:** a placeholder for the sonar display, with the tuner (note, cents, Hz).
- **Split:** Mode and Blend (placeholders for the next batch), Split, Drive, Low Glue (live once the split amp's
  parameters exist), Phase chip (placeholder). Drawer: Slope, Overlap, Clean level, Amp level, Grunt, Attack, Cab
  on, Fizz auto, Fizz.
- **Amp:** capture slot and cab slot, each with file name, status, **Load...** and **Clear**; a session whose file
  has moved shows the saved file name in the warning colour and **Locate...**, which loads the file you pick. Cab IR
  on/off. Drawer: Level match (Normalize).
- **Comp:** On, Amount, Style, Mix, Low Guard, gain-reduction meter. Drawer: Guard freq, Ratio, Knee, Attack,
  Release, Auto release, SC listen, Auto gain, Output, and **Style defaults**.
- **EQ:** on/off, Bass, Low-mid + freq, High-mid + freq, Treble. Drawer: Bass freq, Low-mid Q, High-mid Q.
- **Output:** Output level + meter with Limiter, Gate-open and NaN-guard lamps, Gate on, Mute, Safe DI, True DI
  (live once it exists). Drawers: **Gate** (threshold, hysteresis, release, range) and **Advanced** (limiter on,
  tuner mute, tuner A4).
- One drawer is open at a time; a drawer button shows a dot when a setting inside it is away from its default.
- Every parameter in today's registry has a control on the main panel (header included).
- The theme picked last is used by editors opened later in the same session; saving it per user comes with
  settings.

## Proof

Tests (category `Ui`, `UmbrielBassTests Ui`), on the real processor with the real editor:

- "Editor opens and closes 100 times on the real processor without leaking listeners": 100 cycles (Dev panel and
  drawers exercised), no editor left registered, no desktop windows left, and every parameter changed afterwards
  (an attachment that outlived its editor would crash here, or trip ASan on CI).
- "The refresh timer runs only while the editor is on screen": off when detached, on when shown, off when the
  window or the editor is hidden and when the editor leaves its window. Mutation-checked: without the stop in
  `updateTimer()` it fails ("hiding the window stops the timer", "hiding the editor stops the timer", "detaching the
  editor from its window stops the timer").
- "Every main-panel control is bound to the parameter its ID names": each control moves its parameter and follows
  it back (knob, toggle, choice); bound exactly when the parameter exists; all 40 registry parameters and all 15
  contract IDs have a control.
- "Placeholders for absent IDs are disabled and light up when the parameter exists": with an injected lookup that
  hides compMix it is a disabled placeholder; with one that supplies splitFreq and trueDi from a stand-in processor
  they are live and round-trip. Mutation-checked: with placeholders left enabled, 17 checks fail (for example
  "absent compMix must be a disabled placeholder", "splitFreq: a placeholder must be disabled").
- "The Dev panel has exactly one control per registry parameter": counted per ID against the registry, each bound
  to its own parameter; unknown IDs fall into "Other". Mutation-checked: dropping the last registry parameter
  fails with "Dev panel controls for safeDi -- Expected value: 1, Actual value: 0" and "Dev panel control count --
  Expected value: 40, Actual value: 39".
- "The theme switch changes the LookAndFeel colours": background, knob fill and text colours follow the dark
  tokens and back; new editors open in the theme picked last.
- "A session's missing capture shows Locate..., and locating it loads the capture": from the schema-0 fixture,
  then Load... after locating, Full/Lite enabled for the A2 capture and disabled again after Clear.

Measured (2026-10-29, the Release standalone with the main panel open and no input signal, whole-process CPU over
10 s, two runs each, while a Debug build ran on the same machine, so these are upper bounds):

| Renderer | CPU (% of one core) | Private memory |
|---|---|---|
| Software (used) | 2.7 / 1.7 | 95 MB |
| Direct2D (`UMBRIEL_RENDERER=direct2d`) | 2.3 / 2.5 | 109 MB |

The figures include the standalone's audio processing. Direct2D didn't misbehave here, because an idle panel barely
repaints (the spike's full-core cost came from scrolling a 30 fps spectrogram). The editor keeps the software renderer
until the sonar display is measured on both; CPU with a moving signal is not measured yet.

## Listening sign-off

n/a (no change to the sound; every control drives the same parameters as before)

## Changelog

- 2026-10-29 — Designed main panel (spec layout, Advanced drawers, placeholders for upcoming parameters), generated
  Dev panel, light/dark theme tokens, UiModel facade, software renderer (uncommitted).
