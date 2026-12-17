---
id: editor
name: Editor (designed main panel + Dev panel)
status: building
since: 2026-10-29
last-verified: 2026-12-17
---

# Editor

## What it does

Opening the plugin shows the N3 editor ("frame + slots"): the header (the Umbriel Bass mark, rigs, bass profile, Full /
Lite, Settings, Dev), the **window** (the low-end view and the tuner), the **chain row** (the signal path left to
right: Input, the Comp and Env filter chips, Split, Amp + Cab with its clean band, EQ, the Translate chip, Output,
each with its daily controls) and, below it, the **page** of the station you clicked, which holds every setting of
that station; a **MORE** key folds the less-used ones over the page's graph. **Settings > Developer panel**
swaps in a plain control for every parameter. The look is black anodised metal and black glass with moon knobs;
a silver light theme is in **Settings**. Drag the corner to make the editor bigger or smaller (it keeps its shape and
stays sharp on high-DPI screens); it reopens at the size and in the theme you left it. Everything works from the
keyboard and with a screen reader.

## Why it's built this way

- **Native JUCE, not a web view.** The UI spike measured the web editor at 9-20 % of a core and +162 MB per first
  instance against 5-7 % and about +1 MB for native (see [ui-spike-results.md](../ui-spike-results.md)).
- **Designed panel first, Dev panel one click away.** Peter, 2026-10-29: "perfect" (to the lean: designed panel
  default, dev panel one click away). The Dev panel is generated from the parameter registry, so a parameter added
  later appears there without UI work and nothing is ever unreachable for listening. It was a header key "until the
  designed UI covers every parameter"; the N3 pages do, so since 2026-12-15 it is a Settings item ("Developer panel")
  and off the header (Peter: "I can't remember if that was for me as we were building it or it was a planned
  feature"; kept, not deleted, for listening tests, bug reports and contributors adding parameters). What it has
  that the pages don't: every parameter on one screen, the limiter's reduction in dB and the tuner's cents to a
  tenth. Its Load / Clear rows and "Comp style defaults" duplicate the Amp + Cab and Comp pages and stay so the panel
  works on its own.
- **One door to the processor.** The editor reads and writes only through a small facade (`UiModel`: parameters by
  ID, meters, slot status, quality). Controls bind by parameter ID; an ID the build doesn't have yet renders as a
  disabled placeholder and lights up on its own once the parameter exists, so the split-amp controls are already in
  place.
- **Tokens, not hard-coded colours.** Every colour comes from one of two token tables (N3 dark, silver light) read by
  one LookAndFeel; a skin replaces the tables. Components ask for a look through style hooks (`style::KnobSize`,
  `style::KeyKind`, `setChipLamp`), never by subclassing the LookAndFeel.
- **One bound control per parameter.** Every registry parameter has exactly one `BoundControl` in the editor: the
  tuner's Mute and A4 in the window, every other one on its station's page (all eight pages exist, hidden while
  another shows). Everything else that shows a parameter (the chain row's knobs and keys, the header's Full / Lite,
  the EQ curve's points) is a **mirror**: it reads and writes the parameter by ID with one host gesture and follows
  automation, so there is never a second owner to disagree.
- **Preferences stay out of your sessions.** Theme and window size live in a small settings file of their own, so
  changing them can never change a saved session or the sound.
- **Scaled, not re-laid-out.** The panel is laid out once and drawn at any scale from 75 % to 150 %; JUCE draws text
  and shapes as vectors at the new size (nothing is cached as a bitmap and stretched), so it stays sharp at any size
  and display scaling.
- **An idle editor costs nothing.** One 30 Hz timer drives the readouts, runs only while the editor is on screen and
  repaints a widget only when what it shows changes. The editor uses JUCE's software renderer: in the spike, JUCE 9's
  Direct2D renderer cost a full core on the development machine.

## How it works

- **Look (N3, 2026-11-05):** default size 1440 x 900, scaled 75-150 % (a size saved under the old 1210 px base
  reopens at the same scale). Black anodised face, black glass windows, teal #86CFC4 as the one "live" colour; every
  colour is a token in `Source/ui/Theme.h` (dark default; the silver light table is only tokens). `ThemeLookAndFeel`
  draws the moon knob (knurled edge, lit sphere with a fixed dark-moon crescent, one ivory pointer, lit value ticks;
  ranges across zero light from zero) at the size a control's `style::KnobSize` names, and buttons by
  `style::KeyKind`: machined **key**, **latch** (key with a lamp; ToggleButtons draw as latches), effect **chip** (lamp
  = the effect is on, teal outline = its page is open, optional value on a second line) and station **tab**. Meters
  are segmented. Type is JUCE's default sans tracked out in caps (no bundled face yet). The mark is the Low orbit
  sigil with the Current moon (`Source/ui/Brand.*`: full cut from 64 px, bold below, a hand-hinted 16 px cut) in a
  horizontal or stacked `BrandLockup`; the standalone's icons are rendered from it (`Resources/icons`).
- **Band colours** (N3 as Peter approved it): the **clean band is deep teal** (`Token::bandClean`, #5FA59B) and the
  **amp band is warm ivory** (`Token::bandAmp`, #E3D6BC), the same everywhere: the window's clean and amp levels,
  sonar tint and band handles, the chain row's lanes (the amp lane's line and Amp level caption, the clean lane's line
  and its Low Glue / Clean captions), the Amp + Cab page's section titles ("AMP", "CLEAN BAND"), the Low Glue meter, the
  amp-band voicing graph, and the clean band on the Split and Translate graphs. Teal #86CFC4 (`Token::accent`) stays
  the one "live" colour (lamps, selection, values).
- **Station pages** (`Source/ui/pages/`): `createStationPage()` builds one page per chain-row station for the page
  area of the 1440 x 900 editor (N3's page well: 1408 x 390 at x 16, y 478): a
  head (title, the ON latch alone with no caption, subtitle), set-and-forget controls on the left, a graph on the right and a **MORE**
  key that swaps the graph for the folded controls (a dot while any of them is off its default; a live summary line
  names their values). Every registry parameter except `tunerMute` and `tunerReference` (the window's tuner) has its one
  bound control on exactly one page, per N3-coverage §5; `quality` sits on Amp + Cab under "Capture". Choice
  parameters show as keys that select through their (hidden) bound control. The EQ curve's points and the pages'
  graphs are mirrors, not bound controls. The Phone preview on Translate is hold-to-listen. Each page's UI timer runs
  only while the page is shown (it and every ancestor visible, in a window on screen); a hidden ancestor or
  detaching the page or its wrapper stops it and releases a held Phone preview. On Amp + Cab the capture and Cab IR cards sit above the amp-band
  voicing graph (Grunt / Attack shelves and the Fizz low-pass, the engine's own filters) and MORE folds over the graph
  only. The Env filter's RESPONSE is the filter's own ladder (feedback with its ring cap, taps, Bass keep, makeup), for
  quiet notes. Blend stays live in every mode (in Split it is the band balance); only the Blend filters are Blend-mode
  only. History graphs stop repainting while their value holds. The EQ curve draws a faint live spectrum behind its
  points, labelled "spectrum after the EQ" (the engine's EQ-output tap via `UiModel::readEqSpectrumTap`; FFT on the
  message thread with preallocated buffers, at most 30 fps, only while the page shows; see [Bass EQ](bass-eq.md)).
  The main panel finds the pieces it refreshes by component ID: the capture and Cab IR cards (`slot.capture`,
  `slot.cab`) and the Phone preview key and its note (`phonePreview`, `phoneWarning`). Each page runs its own UI timer
  (only while shown) rather than the optional `RefreshablePage` hook.
- **Layout:** base size 1440 x 900: header (60) and main panel (840: window 228, chain row 180, page 390, footer 30).
- **Header:** the horizontal `BrandLockup` (sigil, UMBRIEL, smaller BASS) top left · RIG `<` name* `>` · Save ·
  **Rigs...** · BASS profile + Calibrate hint · Quality **Full / Lite** (a mirror of `quality`, whose bound control is
  on Amp + Cab under "Capture"; enabled only for A2 captures, with "A2 only" or the error of a failed switch beside it)
  · Settings · Dev.
- **Window:** the low-end view (title + mode line, Split tag, clean/amp levels, string ticks, sum-health strip, Listen
  keys) and the **tuner panel** (big note + octave, cents and "a hair flat", Hz, a -50..+50 cents scale with its
  needle, the sum readout and the Phase chip). The tuner's **Mute** and **A4** are the window's only BoundControls.
- **Chain row:** one engraved groove; stations Input (Trim mirror + meter, Calibrate key lit while uncalibrated),
  Split (Split mirror, Blend mirror in Blend mode, Mode keys), Amp + Cab (capture name/format, a warning look when the
  capture is missing/failed/changed, IR key, Drive; amp lane level; clean lane Low Glue + Clean level; sum node),
  EQ (On + mini curve), Output (Level mirror, meter, Mute, LIMIT lamp greyed while the limiter is off, gate lamp while
  the gate is on, NaN lamp only when tripped, SAFE DI / TRUE DI badge while on); chips Comp (Amount in dB, GR bar) and
  Env filter (Sound) in the Pre tray, Translate (Amount) in the Post tray. The LookAndFeel draws the station names as
  **tabs** and the effects as **chips** (name, value on a second line, the lamp lit while the effect is on: Translate
  while Amount > 0); a click on a Comp or Env filter chip's lamp turns the effect on or off (a mirror key over the
  lamp), anywhere else opens its page. The row's knobs are small moon knobs. No "+" keys, grips or amp-lane slot in
  1.0. Station names and chips are tabs (Space/Return too) with names like "Comp, on, 6.0 dB, GR 2.1 dB". The row's
  knobs and keys are **mirrors**: they read/write the parameter by ID (one host gesture per drag, click or key; they
  follow automation) and are never BoundControls.
- **The open station's tab:** the page well and the tab are one shape with one outline, drawn by `MainPanel::paint`
  (`makeWell`) under the row and the page host, which draw nothing of their own there: the page's top edge turns up
  into the tab through a fillet and comes back down, teal around the tab and on along the page's edge, fading out
  about 240 px past the tab so the page reads as the tab's. A
  station's tab is its column, rising through the groove (`ChainRow::getTabBounds`; the groove and the dividers beside
  it stop there) and its name lights with no box of its own; a chip's tab is its whole tray, under the groove, and
  the open chip keeps its teal outline. Input and Output end at the well's sides, so their tabs run straight up from
  the page's corners. On Amp + Cab the bands are one signal path: a fork, the amp lane through the capture box, Drive
  and the amp level, the clean lane through its caption, Low Glue and the clean level, the sum node, each lane
  stopping at a control and carrying on after it. The lanes follow what plays (`ChainRow::updateLanes`, from
  `engine::ModeMix`): both bands in Split and Blend; in Amp the clean lane, its caption and its knobs dim; in DI mode,
  with Safe DI or True DI on, or with no capture playing, the amp lane dims and the lower lane reads "DI" with Low
  Glue and Clean dimmed (the DI skips them). Dimmed knobs still work. The capture box's second line is the
  description's first two parts ("A2 · 48 kHz", `UiModel::SlotInfo::summary`); the page's card has the whole line
  ("A2 · 48 kHz · Full/Lite · loudness -26.4 dB", `NamModel::describe`).
- **Pages:** all eight are created once (`createStationPage`) and kept; one shows. The selected station is editor-only
  (Input, or the page this processor instance's editor showed last, held on the instance so it dies with it; never in
  the session); `<` `>` keys walk the chain.
- **Footer:** CPU % and latency in ms (the real readouts: `UiModel::getCpuLoad()` / `getLatencyMs()` through
  `Footer::readoutsOf(model)`), host rate and block, engine rate, a hint, "Captures from TONE3000", the version. The
  tuner's big note box is sized from the note's measured width, so sharps ("D#") fit and the octave follows the note.
- **Settings:** Light/Dark theme; **Embed my capture files in sessions**, off by default and saved with the session
  (your own .nam and .wav files travel inside the session, TONE3000 files never do); TONE3000 account; Set up
  Umbriel. Rigs: [rigs](rigs.md); bass profile: [calibration](calibration.md).
- **Hero display** (N19): the sonar, a scrolling low-end spectrogram of your playing (before the compressor) on a log
  axis from 25 Hz to 2 kHz, the clean side tinted cool and the amp side warm; the draggable **Split** line; **Clean**
  and **Amp** level handles; open-string ticks (B E A D G, the one the tuner hears lit); the **sum-health** readout and
  curve; **Solo Clean**, **Solo Amp** and **X-ray**; and the tuner (note, cents, Hz). See the
  [split amp](split-amp.md) for what each does. The sonar draws at most 30 frames a second, only while the display is
  on screen, and stops drawing (no analysis, no repaint) once the input has stayed below -90 dBFS for longer than
  the visible history; the first sound above that wakes it.
- **Slot cards** (Amp + Cab page): capture slot and cab slot cards, each with file name, status, **Load...** and **Clear**. When a session's
  file is **missing** (or **failed** to load, with the reason), the card shows the saved name in the warning colour,
  **Locate...** (pick the file; if it isn't the one the session was saved with, the card says the tone may differ until
  the slot changes again; a session saved before hashes can't tell, so it says nothing) and
  **Reconnect** (look again, for example after plugging a drive back in). When the file at the saved path **changed**
  since the session was saved, it plays with a **CHANGED** badge, **Locate...** and **Use this file**. A file played
  from the model store says so.
- Every parameter in today's registry has exactly one bound control in the editor (the window or a page).
- **Size:** drag the corner (or let the host resize it); the editor keeps its aspect ratio between 75 % and 150 % of
  its base size (1440 x 900). Each instance reopens at its own last size; a new instance opens at the size used last.
- **Theme and size** are saved in `ui-settings.xml` in the user app-data folder (`%APPDATA%\Umbriel Audio\Umbriel
  Bass\` on Windows), written atomically; a missing or damaged file just means defaults. With several editors open, each writes only what it
  changed (re-reading the file first), so one never undoes another's theme or size.
- **Keyboard:** Tab moves in signal order: the header, the window, the chain row's stations and chips (Input, Comp,
  Env filter, Split, Amp + Cab, EQ, Translate, Output; Space or Return opens a page), then the open page (its MORE
  controls once MORE is open; a hidden page can't be reached). Knobs: arrows move 1 % (Shift for fine steps),
  Page Up/Down 10 %, Home/End to the ends; toggles: Space or Return; choices: arrows. Each key press is one host
  gesture (one undo step). The focused control has a ring in the theme's strong accent.
- **Tooltips:** the editor owns a tooltip window in plugin hosts (VST3, CLAP); in the standalone the app window's
  one shows them, so never two.
- **Screen readers:** every control has its parameter's full name, a description, and its value with the unit;
  placeholders say they are coming in a later build.

## Proof

Station pages (category `Pages`, `UmbrielBassTests Pages`), on the real processor: each page binds exactly its
N3-coverage §5 list and the union is the registry minus the two tuner IDs, each once; a choice key is one host
gesture; MORE folds hold §5's MORE lists and the dot follows folded controls only; an EQ point drag is one gesture each
for gain and frequency, keyboard nudges one each; the Env filter graph follows an injected cutoff source and its Sound
keys draw Funk band-pass and Growl deep low-pass; the Phone preview is on only while held (off on release, focus loss,
hide, destroy; a session saved mid-hold restores it off), and turns off when an ancestor hides or the page or its
wrapper is detached; the Amp + Cab cards show missing, failed and changed; page timers run only while shown (stopping
for a hidden ancestor or a detached page or wrapper). Review fixes: Blend stays enabled in all four modes (the Blend
filters only in Blend); Amp + Cab MORE leaves both cards and every main control visible and uncovered; the voicing
graph matches the engine's shelves and Fizz LPF measured by impulse response (within 0.05 dB) and follows Grunt,
Attack and Fizz; the Env RESPONSE matches the real `EnvelopeFilter`'s measured wet response (four cases, within 0.2 dB);
"Calibrate new bass..." asks for the dialog each time and the picker returns to the active profile; history graphs
stop repainting once a held value fills them (on the Comp page with no signal too).
F3 polish: "Page heads: the ON latch alone (no caption), centred on the head's line, inside the head" (Comp, Env filter,
EQ); `ChainRow` "The page area is N3's 1408 x 390 well at (16, 478); every page's contents fit inside it, MORE open or
closed" (every visible component of every page, folds open and closed). Mutation-checked (2026-11-05): the "On"
caption back fails 3 checks ("no caption above the latch, found "On" (Comp)"), the old page bounds fail 3 ("the page
well: 20 480 1400 382"), the ungated Low Glue meter fails "the peak-hold meter reads no reduction either" (7.15 dB).
On/off keys: `ChainRow` "A toggle that is off never reads "On"..." sets every bound toggle off, on and off again and
checks each key's text ("On" / "Off"), its toggle state and its screen-reader name, checked state and value, the chain
row's EQ key, and that no off key anywhere in the editor reads "On". Mutation-checked (2026-11-05): a key fixed at
"On" (and the row's EQ key without its "Off") fails 80 checks.
N3 structure (category `ChainRow`, `UmbrielBassTests ChainRow`): every station and chip opens its page and only that
page shows, `<` `>` walk the chain, the choice never touches the session; Tab goes header, window, stations in signal
order, then the open page (hidden pages unreachable) and the tabs' names describe the station; mirrors move their
parameter with one gesture per drag/click/key and follow automation; no "+"/grip components; every BoundControl in the
editor is reported once (hidden pages included), the tuner's Mute and A4 bound in the window; a missing capture shows
the warning look; the footer's reading path (readoutsOf + refresh) shows and follows a nonzero source; every tuner
note name (five sharps) fits its box with the octave after it and the cents after that; a new processor in a deleted
one's memory opens on Input; no row or page timer runs while hidden. `Ui` "Every main-panel
control is bound..." now also checks that every BoundControl in the editor is one the panel reports and that hidden
pages are searched. Mutation-checked (2026-11-05): reversed station focus order, a key mirror that never ends its
gesture, a "+" key on the row, no capture warning, a footer refresh that ignores its readouts (3 checks fail), a
readoutsOf that ignores its source (3 fail), the old fixed 64 px note box (10 fail: "D#: the note box (64 px) holds
the note (83.7 px)"), a station memory that outlives the instance (fails "a new instance opens on Input"), all pages
shown, getControls() skipping hidden pages, and a page with a public running timer each fail their test (a private
Timer base is invisible to the timer check).

After the merge (2026-11-05): the timer check also asks every station page whether its own timer runs
(`StationPage::isTicking()`), so a hidden page that ticks, or a shown one that doesn't, fails. "The footer reads CPU
and latency..." opens the real editor on a processor prepared at 44.1 kHz with an A2 capture played for 200 blocks:
the footer shows the processor's reported latency in ms (`1000 * getLatencySamples() / 44100`, nonzero) and the
measured CPU load (nonzero), never "0.0". The binding rule is checked from both sides: `Ui` "Every main-panel control
is bound..." collects the BoundControls of the window and each of the eight pages (hidden ones included; each page
binds some), finds exactly one per registry ID, nothing outside the registry, exactly the tuner's two in the window,
none in the header, and that `getControls()` reports exactly those; `ChainRow` checks the header holds none too. The
header's Full / Lite writes Quality and the Amp + Cab page's bound control follows. The keyboard check covers the open
page's MORE controls (unreachable while folded, reached after the row once open) and its choice keys. The resize check
opens every page in turn (every control inside the editor at six sizes). The Phone preview test (category `Wiring`)
holds the key with Space, checks a toggle-state change can't latch it on, and releases it.

Tests (category `Ui`, `UmbrielBassTests Ui`), on the real processor with the real editor:

- "Editor opens and closes 500 times on the real processor without leaking listeners": 500 cycles (Dev panel,
  drawers and resizing exercised), no editor left registered, no desktop windows left, and every parameter changed afterwards
  (an attachment that outlived its editor would crash here, or trip ASan on CI).
- "The refresh timer runs only while the editor is on screen": off when detached, on when shown, off when the
  window or the editor is hidden and when the editor leaves its window. Mutation-checked: without the stop in
  `updateTimer()` it fails ("hiding the window stops the timer", "hiding the editor stops the timer", "detaching the
  editor from its window stops the timer").
- "Every main-panel control is bound to the parameter its ID names": each control moves its parameter and follows
  it back (knob, toggle, choice); bound exactly when the parameter exists; every registry parameter and all 18
  contract IDs have a control, exactly one per ID across the window and the eight pages (see above).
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
  included, every page opened in turn), and no component is drawn through a cached bitmap.
- "Settings: "Embed my capture files in sessions" drives the processor's embedding flag", with the TONE3000 note.
- mode, blend, levelLock, cleanLpf and ampHpf have controls, are disabled placeholders while absent, and bind and
  round-trip when a stand-in processor supplies them.

Accessibility (category `Accessibility`, `UmbrielBassTests Accessibility`, the editor in a desktop window):

- "Every control has an accessible name, and every value control speaks its value in its unit": every interactive
  element on the main panel, in each drawer and on the Dev panel; each parameter control's accessible name is its
  parameter's name, with a description, and a knob's value text carries its unit. Mutation-checked: without the name
  on the focus target it fails ("main panel: an unnamed class umbriel::ui::BoundControl::Knob at 22 102 74 72", ...).
- "Tab visits every control, in signal order: header, window, the chain row's stations, the open page", with each
  page open in turn; following Tab gives the same order and a hidden page's controls can't be reached (N3; the
  pre-N3 version, with modules and drawers, was mutation-checked against a lost focus order).
- "The keyboard operates knobs, toggles and choices, one host gesture per key".
- "Keyboard focus draws the theme's focus ring on knobs, toggles, choices and buttons": ring-coloured pixels appear
  in a snapshot only with focus. Mutation-checked: without the ring on buttons, "Settings button: focus adds
  ring-coloured pixels (0 -> 0)".

Hero display (category `HeroDisplay`, `UmbrielBassTests HeroDisplay`; headless, plus the real editor in a window for
the timer and accessibility checks). The display's own controls are listed under the [split amp](split-amp.md); the
editor-level checks:

- "The sonar draws the injected tap without allocating per frame": a 100 Hz sine at -12 dBFS reads 0.905 in the
  100 Hz column, 0.000 at 1 kHz; 30 frames (tap read, FFT, new row) make 0 heap operations, and the paint makes
  exactly what one bare image blit of the same picture makes in JUCE's software renderer (a clip region per blit
  inside JUCE: 60 heap operations per 30 in Release, 210 in Debug where malloc and free are counted too), so it adds
  none of its own. Silence fades the picture; once it is
  blank, frames draw nothing until sound returns. Mutation-checked: a buffer allocated per frame fails ("no heap
  allocation in a frame's analysis -- Expected value: 0, Actual value: 60"); drawing on through silence fails
  ("blank and silent: no rows drawn, no repaints -- Expected value: 268, Actual value: 278").
- "The sonar idles on a silent input that keeps arriving (below -90 dBFS), and wakes on signal": the engine pushes
  every block, so the tap delivers a -100 dBFS sine every frame; 165 frames draw over the first 174 (164 rows of
  history), then 0 over the next 60 while the tap is still drained; a -80 dBFS signal draws the next frame, and every
  frame after. Mutation-checked: idling only when nothing arrives fails ("silent past the visible history: no
  analysis, no rows, no repaints -- Expected value: 174, Actual value: 234").
- "The sonar draws at most 30 fps and its timer runs only while the display shows": advance() called every 1 ms for
  3 s draws 90 frames; the timer interval is 34 ms; it runs with the editor on screen and stops when the editor is
  hidden, when the display is hidden and with the Dev panel in front, and the editor's tick restarts it. Mutation-checked:
  without the pacing, 3000 frames; without the stop, "hidden: the next tick stops the timer (no analysis)" fails.
- "The Split line, band handles and Listen buttons are named and valued for screen readers": in the window the
  accessibility tree reads "Split = 220 Hz, Clean level = 0.0 dB, Amp level = -inf, Solo Clean = Off, Solo Amp = Off,
  X-ray = Off"; the Listen buttons report themselves checkable, and checked only for the listening mode (off, after a
  latching click on Solo Amp, after a screen reader's toggle of X-ray, and off again); Tab reaches the line and the
  handles; the Accessibility category's completeness walk covers them too. Mutation-checked: without the buttons
  being toggleable, "off: Solo Clean reports itself checkable" and "X-ray has a toggle action" fail.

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
until the sonar display is measured on both; CPU with a moving signal is not measured yet. The sonar is wired
to the processor's tap (2026-10-30); the software-vs-Direct2D measurement with a moving picture is still to do.

### N3 look (category `Look`, `UmbrielBassTests Look`)

Headless, rendering into images: every theme token is set, and every text tier (ink, inkMuted, engrave, accent,
warning, alert) reads at 4.5:1 or better on every ground (surface, raised, sunken, glass) in both tables; dark is the
default; the moon knob paints at each `style::KnobSize` (lit ticks follow the value, the crescent never turns, the
sizes differ, a Slider is drawn at the size its hook names); each `style::KeyKind` paints with its lamp, selection,
hover, pressed and disabled states, a chip's lamp independent of its page; toggles draw as latches; menus, choice
boxes and tooltips paint; meters are segmented; the 16 px sigil follows its hand-hinted map with no half-covered
pixel; the full and bold cuts and both lockups paint; the committed app icons match the Brand code; the editor is
1440 x 900 at 75-150 %; a size saved under the pre-N3 1210 px base opens at the same scale and is rewritten under
the new base. Mutation-checked (2026-11-05): inkMuted at #70757A ("text token 4 on ground 1 is 3.55:1"), the slider
ignoring its size hook ("the knob size property changes the drawing"), lamps never lit ("kind 1: on/selected lights
teal", "toggle on: lamp lit"), the 16 px cut drawn as vectors ("no anti-aliased (half-covered) pixels at 16 px",
99), the migration ignoring the old base ("125 % stays 125 %": 1512), max scale 2.0 ("150 % at most": 2880).

## Listening sign-off

n/a (no change to the sound; every control drives the same parameters as before)

## Changelog

- 2026-10-29 — Designed main panel (spec layout, Advanced drawers, placeholders for upcoming parameters), generated
  Dev panel, light/dark theme tokens, UiModel facade, software renderer (a8b7ad3).
- 2026-10-30 — Resizable editor (fixed aspect, 75-200 %), accessibility (names, values with units, signal-order Tab,
  keyboard knobs/toggles/choices, focus ring), 500x open/close test, EQ order fix, theme and size in ui-settings.xml,
  slot card states (changed/missing/failed with Locate..., Reconnect, Use this file), embed toggle in Settings,
  next-batch controls bound by ID (fa58159).
- 2026-10-30 — Review fixes: no false "not the session's file" note when a pre-hash session is relinked; the note
  clears whenever the slot changes (restore, Reconnect, rig); editors merge their UI settings per field (fa58159).
- 2026-10-30 — Hero display: sonar (30 fps cap, stops when hidden or idle), draggable Split line, band level
  handles, open-string ticks, sum health, Listen buttons, tuner; two band colour tokens (1464fb4).
- 2026-10-30 — Hero display review fixes: the sonar idles on a silent input that keeps arriving (below -90 dBFS),
  not only when nothing arrives; the Listen buttons report checkable/checked to screen readers; a double-click's
  reset lands with its second press, so JUCE's real event order gives 150 Hz in two gestures (1464fb4).
- 2026-11-05 — Tooltips show in plugin hosts: the editor owns a TooltipWindow (none in the standalone, whose window
  has one); FirstRun test "Tooltips: the editor owns one TooltipWindow..." (aadac67).
- 2026-11-05 — N3 look (U1): N3 theme tokens (black anodised + glass, teal #86CFC4, band, key, knob and meter
  tokens; dark default, silver light table kept as a Settings option), moon knobs per `style::KnobSize`, machined keys
  per `style::KeyKind` (key, latch, chip, tab), segmented meters, N3 menus / choice boxes / text boxes / scroll bars /
  tooltips, the Low orbit sigil (full, bold, hand-hinted 16 px) with horizontal and stacked lockups, app icons from the
  Brand code, base layout 1440 x 900 at 75-150 % with old sizes migrated at the same scale; `Look` tests (d800160).
- 2026-11-05 — N3 station pages (lane U3): `createStationPage` with all eight pages, every parameter but the tuner's
  bound once across them, MORE folds with the dot, EQ curve editor, Env filter live graphs (Funk/Growl shapes fixed),
  hold-to-listen Phone preview, UiModel calibration status; tests category `Pages` (d800160).
- 2026-11-05 — U3 review fixes: Blend enabled in Split mode; Amp + Cab cards and controls stay put under MORE, new
  voicing graph; Input picker always shows the active profile; Env RESPONSE from the DSP's ladder; page timers and the
  Phone preview follow ancestors and detaching; idle history graphs don't repaint; EQ spectrum noted as not built
  (d800160).
- 2026-11-05 — N3 structure: 1440 x 900 base, header relayout (brand slot, Rigs...), window with the tuner panel
  (Mute + A4 bound there), chain row with mirrors, page host (one page per station, editor-only selection), footer;
  temporary legacy pages; ChainRow tests (d800160).
- 2026-11-05 — N3 review fixes: footer readouts through readoutsOf (tested with a nonzero source), tuner note box
  sized to the note (sharps fit, octave after it), page memory on the processor instance (d800160).
- 2026-11-05 — N3 readouts behind UiModel (lane U4): envelope filter cutoff (Hz, 0 while off), Low Glue gain
  reduction (peak-held 50–100 ms on the audio thread so a 30 Hz read sees every block's peak, the comp meter's sign), CPU load (juce::AudioProcessLoadMeasurer, 0..1) and latency in ms;
  published by the audio thread as relaxed atomics, never exchanged; category "Readouts" (d800160).
- 2026-11-05 — N3 editor integrated: the station pages under the chain row (the temporary grid removed), the cards
  and the Phone preview found by component ID, the Phone preview hold-to-listen only (no latch path); Quality bound
  once, on Amp + Cab, with the header's Full / Lite a mirror (hint and error text kept); the brand lockup in the
  header; chips and tabs drawn by the LookAndFeel (chip lamps from the effect's state, the Comp / Env lamp click a
  mirror key over it), the row's mini moon knobs; band colours teal (clean) and ivory (amp) across window, lanes,
  page sections, meters and graphs; the footer shows the real CPU and latency readouts; choice keys report the
  selected item to screen readers; tests extended for the binding rule (window + eight pages, exactly one per ID,
  none in the header), the footer's real readouts, MORE folds and choice keys in Tab order and accessibility, every
  page in the resize check, page timers; editor shots via `UMBRIEL_WRITE_EDITOR_SHOTS` (d800160).
- 2026-11-05 — Docs for the N3 editor (lane F1): the user guide rewritten as an N3 walkthrough (header, window,
  chain row, all eight pages, standalone, sessions, TONE3000, troubleshooting) with real screenshots in
  `docs/images/`; the shot mode now plays a synthetic bass riff through the processor and drives the editor's, the
  page's and the sonar's ticks so the displays show a signal, and also writes page, header, window, chain-row and
  light-theme shots (test-only; `docs/images/README.md`); ARCHITECTURE.md signal flow, threads and editor sections
  brought up to date (858ae1b).
- 2026-11-05 — F3 polish: page heads show the ON latch alone (the small "On" caption dropped, the latch on the
  title's line); the page area is N3's 1408 x 390 well (was 1400 x 382); the engine's peak-hold Low Glue meter
  (`Meters::lowGlueGainReductionDb`) is gated like the readout, so it reads 0 at Low Glue 0 % (`Readouts` "Low Glue gain
  reduction: ... 0 when off (readout and meter)") (858ae1b).
- 2026-11-05 — The EQ curve's faint live spectrum (lane F2): the engine's EQ-output tap read through
  `UiModel::readEqSpectrumTap`, drawn behind the points only while the page shows (see [Bass EQ](bass-eq.md))
  (858ae1b).
- 2026-11-05 — On/off keys read their state: every toggle's key (page head latches, Mute, Gate, Limiter, Safe DI, True
  DI, the tuner's Mute and the MORE toggles) reads "On" or "Off" with its lamp, and the chain row's EQ key too; they
  used to read "On" whatever the state. Screen readers keep the parameter's name and On / Off. `ChainRow` "A toggle
  that is off never reads "On"..." (every bound toggle off, on, off; the row's EQ key; no off key anywhere in the
  editor reads "On"); mutation-checked: a key fixed at "On" fails 80 checks (858ae1b).
- 2026-11-05 — `docs/images` regenerated from the integrated editor (no "On" caption on the heads, the taller page
  well, the EQ spectrum, On / Off keys); the shot mode now also drives the EQ spectrum's frame (858ae1b).
- 2026-12-14 — Visual pass on the open station's tab (Peter: "the lines don't connect right and it's tough to discern
  what exactly is happening"): the tab and the page well are now one shape with one outline (`makeWell` in
  `MainPanel`), replacing a plate, a neck and a page outline drawn by three components that never met; the selected
  station name lost its second box; Input and Output moved in to the well's sides (their tabs used to overhang it);
  a chip's tab is its tray. Amp + Cab's lanes redrawn as a connected path (fork, lanes that stop at each control,
  sum node) instead of lines under the knobs and through the "CLEAN BAND" caption. Graph labels sit on backings and
  out of the curves' way (Input, Output and Comp history readouts, the Env filter's "now" / "at rest" / "fully open",
  Translate's range, units as "1.5 kHz"); the Env filter's Sound keys put the name above the shape, not through it;
  header, Listen and page `<` `>` keys got room for their text, and the last page's lone `<` key takes the corner.
  The teal runs on along the page's edge and fades with distance from the tab (Peter picked it over stopping at the
  join and over a frame around the whole page: "B is clean").
  The tuner reads "-3 cents" (the unit as small text on the number's baseline) instead of a cent sign, and the row's
  Calibrate key no longer adds a "!" while uncalibrated (it is still lit); the tuner-fit test measures the new unit.
  The Amp + Cab lanes follow what plays (Amp: the clean lane dims; DI mode, Safe DI, True DI or no capture: the amp
  lane dims and the lower lane reads "DI"), and the capture line reads "A2 · 48 kHz · Full/Lite · loudness ..."
  instead of NAM's class name and "|" separators, with the row showing the first two parts: `ChainRow` "The Amp +
  Cab lanes follow what plays..." (it caught the constructor overwriting the "DI" caption while it was being written).
  The shot mode also writes the chain row in Amp and DI modes.
  `ChainRow` "The selected station's tab stays within the page's sides..."; mutation-checked: a page that draws its
  own closed outline again and Input back at the window's edge fail 9 checks (fcaea05).
- 2026-12-15 — The Dev panel moved from a header key to **Settings > Developer panel** (ticked while it shows), with
  a "Back to the editor" key on the panel; the header's keys got its room. `UI` "The Dev panel has exactly one
  control per registry parameter; it opens from Settings and has a way back" (99034f1).
- 2026-12-17 — Memory no longer creeps up while the editor is open and parameters are automated. The 8-hour soak
  (`./build.ps1 -Soak -SoakSeconds 28800 -SoakCategory Soak`) grew by about 90 MB: JUCE's Windows accessibility code
  allocates a string for every "name changed" or "value changed" event of a control with a text value and never frees
  it. Heap snapshots showed only 16- and 32-byte blocks piling up (about 3,450 per minute of audio), none with the
  editor closed or hidden from accessibility. `tools/patches/juce.cmake` frees the string after the event is raised
  (JUCE 9.0.3; upstream master and develop had the same code that day). With the patch the same soak passes: memory
  flat, about 29,500 live blocks throughout (uncommitted).
