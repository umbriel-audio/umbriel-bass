---
id: editor
name: Editor (designed main panel + Dev panel)
status: building
since: 2026-10-29
last-verified: 2026-10-30
---

# Editor

## What it does

Opening the plugin shows the designed main panel: one signal line from left to right, Input, the hero display and
Output on top, then Comp, Split, Amp and EQ, with each module's less-used settings in an **Advanced** drawer
underneath. A **Dev panel** button in the header swaps in a plain control for every parameter, so every knob stays
reachable while the designed panel is still growing. Light and dark themes are in **Settings**. Drag the corner to make
the editor bigger or smaller (it keeps its shape and stays sharp on high-DPI screens); it reopens at the size and in
the theme you left it. Everything works from the keyboard and with a screen reader.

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
- **Preferences stay out of your sessions.** Theme and window size live in a small settings file of their own, so
  changing them can never change a saved session or the sound.
- **Scaled, not re-laid-out.** The panel is laid out once and drawn at any scale from 75 % to 200 %; JUCE draws text
  and shapes as vectors at the new size (nothing is cached as a bitmap and stretched), so it stays sharp at any size
  and display scaling.
- **An idle editor costs nothing.** One 30 Hz timer drives the readouts, runs only while the editor is on screen and
  repaints a widget only when what it shows changes. The editor uses JUCE's software renderer: in the spike, JUCE 9's
  Direct2D renderer cost a full core on the development machine.

## How it works

- **Header:** Rig prev/next/save and Bass profile (placeholders until rigs and calibration are wired in) · Quality
  Full/Lite (live; enabled only for A2 captures, with the reason shown when a switch failed) · Settings (Light/Dark
  theme; **Embed my capture files in sessions**, off by default and saved with the session: your own .nam and .wav
  files travel inside the session, TONE3000 files never do) · Dev panel toggle.
- **Input:** Trim + meter, Calibrate (placeholder). Drawer: Sub HPF.
- **Hero display:** a placeholder for the sonar display, with the tuner (note, cents, Hz).
- **Split:** Mode and Blend (placeholders until the next batch adds them), Split, Drive, Low Glue, Phase chip
  (placeholder). Drawer: Slope, Overlap, Clean level, Amp level, Grunt, Attack, Cab on, Fizz auto, Fizz, and Level
  lock, Clean LPF, Amp HPF (placeholders until the next batch adds them).
- **Amp:** capture slot and cab slot cards, each with file name, status, **Load...** and **Clear**. When a session's
  file is **missing** (or **failed** to load, with the reason), the card shows the saved name in the warning colour,
  **Locate...** (pick the file; if it isn't the one the session was saved with, the card says the tone may differ until
  the slot changes again; a session saved before hashes can't tell, so it says nothing) and
  **Reconnect** (look again, for example after plugging a drive back in). When the file at the saved path **changed**
  since the session was saved, it plays with a **CHANGED** badge, **Locate...** and **Use this file**. A file played
  from the model store says so. Cab IR on/off. Drawer: Level match (Normalize).
- **Comp:** On, Amount, Style, Mix, Low Guard, gain-reduction meter. Drawer: Guard freq, Ratio, Knee, Attack,
  Release, Auto release, SC listen, Auto gain, Output, and **Style defaults**.
- **EQ:** on/off, Bass, Low-mid + freq, High-mid + freq, Treble, in that order. Drawer: Bass freq, Low-mid Q, High-mid Q.
- **Output:** Output level + meter with Limiter, Gate-open and NaN-guard lamps, Gate on, Mute, Safe DI, True DI
  (live once it exists). Drawers: **Gate** (threshold, hysteresis, release, range) and **Advanced** (limiter on,
  tuner mute, tuner A4).
- One drawer is open at a time; a drawer button shows a dot when a setting inside it is away from its default.
- Every parameter in today's registry has a control on the main panel (header included).
- **Size:** drag the corner (or let the host resize it); the editor keeps its aspect ratio between 75 % and 200 % of
  its base size (1210 x 648). Each instance reopens at its own last size; a new instance opens at the size used last.
- **Theme and size** are saved in `ui-settings.xml` in the user app-data folder (`%APPDATA%\Umbriel Audio\Umbriel
  Bass\` on Windows), written atomically; a missing or damaged file just means defaults. With several editors open, each writes only what it
  changed (re-reading the file first), so one never undoes another's theme or size.
- **Keyboard:** Tab moves through the controls in signal order (header, Input, Comp, Split, Amp, EQ, Output, then the
  open drawer; a module's Advanced button comes after its controls). Knobs: arrows move 1 % (Shift for fine steps),
  Page Up/Down 10 %, Home/End to the ends; toggles: Space or Return; choices: arrows. Each key press is one host
  gesture (one undo step). The focused control has a ring in the theme's strong accent.
- **Screen readers:** every control has its parameter's full name, a description, and its value with the unit;
  placeholders say they are coming in a later build.

## Proof

Tests (category `Ui`, `UmbrielBassTests Ui`), on the real processor with the real editor:

- "Editor opens and closes 500 times on the real processor without leaking listeners": 500 cycles (Dev panel,
  drawers and resizing exercised), no editor left registered, no desktop windows left, and every parameter changed afterwards
  (an attachment that outlived its editor would crash here, or trip ASan on CI).
- "The refresh timer runs only while the editor is on screen": off when detached, on when shown, off when the
  window or the editor is hidden and when the editor leaves its window. Mutation-checked: without the stop in
  `updateTimer()` it fails ("hiding the window stops the timer", "hiding the editor stops the timer", "detaching the
  editor from its window stops the timer").
- "Every main-panel control is bound to the parameter its ID names": each control moves its parameter and follows
  it back (knob, toggle, choice); bound exactly when the parameter exists; all 40 registry parameters and all 18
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
- Slot card: "a changed file shows the Changed badge and "Use this file" accepts it"; "Locate... says when the chosen
  file isn't the one the session saved" (no note for the session's own file, a note for another, cleared by a plain
  load); "Locate... on a session saved before hashes shows no mismatch note"; "the Locate... note goes away when a
  restore or Reconnect changes the slot" (and the card shows the status line again); "a missing file offers
  Reconnect, which finds it once it's back". Mutation-checked: showing the note without a saved hash, keeping it
  across a host restore, and keeping it after Reconnect each fail their check.
- "EQ controls read Bass, Low-mid, LM freq, High-mid, HM freq, Treble" (the controls' reading order on screen).
  Mutation-checked: the old order fails with "Actual value: eqBass, eqLowMid, eqLowMidFreq, eqTreble, eqHighMid,
  eqHighMidFreq".
- UI settings file: "round trip"; "damaged or foreign files read as defaults" (empty, not XML, truncated, another
  root, out-of-range values); "a failed write leaves the old file intact and no stray files" (simulated failure
  before the replace: byte-for-byte unchanged). Mutation-checked: writing in place fails 5 checks, among them "the
  settings file is byte-for-byte unchanged".
- "Theme and editor size persist in the UI settings file, per instance, and never touch the session": the session
  blob is byte-identical before and after a theme change and a resize.
- "UI settings: two open editors save only what each changed, never each other's changes": B saves dark, A (size
  only) closes, B closes: the file keeps both. Mutation-checked: saving the whole snapshot fails "closing A (which
  changed only its size) kept B's theme".
- "Resizing keeps the aspect ratio, the limits and every control inside the editor" (six requested sizes, extremes
  included), and no component is drawn through a cached bitmap.
- "Settings: "Embed my capture files in sessions" drives the processor's embedding flag", with the TONE3000 note.
- mode, blend, levelLock, cleanLpf and ampHpf have controls, are disabled placeholders while absent, and bind and
  round-trip when a stand-in processor supplies them.

Accessibility (category `Accessibility`, `UmbrielBassTests Accessibility`, the editor in a desktop window):

- "Every control has an accessible name, and every value control speaks its value in its unit": every interactive
  element on the main panel, in each drawer and on the Dev panel; each parameter control's accessible name is its
  parameter's name, with a description, and a knob's value text carries its unit. Mutation-checked: without the name
  on the focus target it fails ("main panel: an unnamed class umbriel::ui::BoundControl::Knob at 22 102 74 72", ...).
- "Tab visits every control, in signal order: header, Input, Comp, Split, Amp, EQ, Output, drawer", with each drawer
  open in turn; following Tab gives the same order. Mutation-checked: without the modules' focus order it fails
  ("main panel: Output comes before EQ", "Input advanced: the drawer comes last").
- "The keyboard operates knobs, toggles and choices, one host gesture per key".
- "Keyboard focus draws the theme's focus ring on knobs, toggles, choices and buttons": ring-coloured pixels appear
  in a snapshot only with focus. Mutation-checked: without the ring on buttons, "Settings button: focus adds
  ring-coloured pixels (0 -> 0)".

Measured (2026-10-29, the Release standalone with the main panel open and no input signal, whole-process CPU over
10 s, two runs each, while a Debug build ran on the same machine, so these are upper bounds):

| Renderer | CPU (% of one core) | Private memory |
|---|---|---|
| Software (used) | 2.7 / 1.7 | 95 MB |
| Direct2D (`UMBRIEL_RENDERER=direct2d`) | 2.3 / 2.5 | 109 MB |

Re-measured 2026-10-30 with the resizable, accessible editor (same method, software renderer, other builds running on
the machine, so upper bounds): 3.0 % and 3.1 % of one core, 96 MB. Informational only: this method can't separate the
editor's idle cost (target 2 % of a core) from the audio processing.

The figures include the standalone's audio processing. Direct2D didn't misbehave here, because an idle panel barely
repaints (the spike's full-core cost came from scrolling a 30 fps spectrogram). The editor keeps the software renderer
until the sonar display is measured on both; CPU with a moving signal is not measured yet.

## Listening sign-off

n/a (no change to the sound; every control drives the same parameters as before)

## Changelog

- 2026-10-29 — Designed main panel (spec layout, Advanced drawers, placeholders for upcoming parameters), generated
  Dev panel, light/dark theme tokens, UiModel facade, software renderer (96601fb).
- 2026-10-30 — Resizable editor (fixed aspect, 75-200 %), accessibility (names, values with units, signal-order Tab,
  keyboard knobs/toggles/choices, focus ring), 500x open/close test, EQ order fix, theme and size in ui-settings.xml,
  slot card states (changed/missing/failed with Locate..., Reconnect, Use this file), embed toggle in Settings,
  next-batch controls bound by ID (uncommitted).
- 2026-10-30 — Review fixes: no false "not the session's file" note when a pre-hash session is relinked; the note
  clears whenever the slot changes (restore, Reconnect, rig); editors merge their UI settings per field (uncommitted).
