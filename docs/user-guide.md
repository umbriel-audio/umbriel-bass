# Umbriel Bass user guide

This guide walks through the editor the way you'll meet it: the header, the window at the top, the chain row, and the
page each station opens, then the standalone app, sessions, TONE3000 and what to do when something goes wrong. For
how each feature is built and tested, follow the links to the [feature registry](features/README.md).

Some features are new and their sounds are still being tuned by ear. They're marked **New; tuning in progress**:
they work and are tested, but their default values may change in a later release.

## Contents

- [The editor at a glance](#the-editor-at-a-glance)
- [The header](#the-header)
- [The window: low-end view and tuner](#the-window-low-end-view-and-tuner)
- [The chain row](#the-chain-row)
- [The pages](#the-pages)
  - [Input](#input) · [Comp](#comp) · [Env filter](#env-filter) · [Split](#split) · [Amp + Cab](#amp--cab) ·
    [EQ](#eq) · [Translate](#translate) · [Output](#output)
- [The standalone app](#the-standalone-app)
- [Sessions and missing files](#sessions-and-missing-files)
- [TONE3000](#tone3000)
- [Troubleshooting](#troubleshooting)

## The editor at a glance

![The Umbriel Bass editor: header, the low-end window with the tuner, the chain row, and the Amp + Cab page](images/editor.png)

From top to bottom:

| Part | What it holds |
|---|---|
| **Header** | The Umbriel Bass mark, rigs, your bass profile, Full / Lite and Settings |
| **Window** | The low-end view (a live picture of your low end, the Split line and the band levels), Listen, sum health and the tuner. Always visible |
| **Chain row** | Your signal path left to right, one station or chip per stage, with the controls you reach for daily |
| **Page** | Everything about the station you clicked: every control, a graph, and a **MORE** fold for the rare settings |
| **Footer** | CPU load, the latency reported to your DAW, the host's sample rate and block size, the engine rate (48 kHz) and the version |

The signal runs in the chain row's order: Input (trim, calibration, sub filter) → **Comp** → **Env filter** → the
**Split** into a clean low band (with Low Glue) and an amp band (Grunt/Attack, Drive, the capture, the cab) → the
bands sum → gate → **EQ** → **Translate** → limiter → **Output**.

Every control's value shows under it, and hovering shows its name. Knobs: drag up or down. On a page, click a knob's
value to type a new one; the small knobs on the chain row and the handles in the window take Shift for fine moves and
a double-click to go back to the default. Everything works from the keyboard: **Tab** moves through the window,
the chain row and the open page in signal order; arrows move a knob (Shift for fine steps), Page Up/Down move it
further and Home/End go to the ends; Space or Return presses a key. The editor works with a screen reader: every
station, chip and control has a name that says what it is and what it's set to.

Drag the editor's bottom-right corner to make it bigger or smaller (75 % to 150 % of 1440 x 900; it keeps its shape
and stays sharp). It reopens at the size and in the theme you left it.

## The header

![The header: rig controls, bass profile, Calibrate, Full / Lite and Settings](images/header.png)

**Rig** `<` *name* `>` **Save** **Rigs...** A rig is a whole sound saved under a name: every setting plus which
capture and cab IR it uses. Details: [Rigs](features/rigs.md).

- `<` and `>` step through all rigs (and wrap around). Click the rig name, or **Rigs...**, to open the rig browser:
  factory rigs and your own, load with a click, delete your own. **Save** keeps what you're playing as one of your
  rigs, and asks before replacing one with the same name.
- Once you change anything a rig sets, its name gets a `*`.
- Switching rigs never clicks or drops out, and lands at the level a fresh plugin with that rig would play at.
- A rig doesn't carry your bass profile, Input trim, Quality, Mute, Tuner Mute, Tuner A4, SC listen, Safe DI or True
  DI: those belong to you and your bass, so a rig sounds the same on every bass.
- Rigs point at captures; they never contain them. A rig whose capture isn't on this computer still loads, and the
  Capture card shows the missing-file actions (see [Sessions and missing files](#sessions-and-missing-files)).
- The starter rigs (DI starter, Studio DI, Punchy Fingers, Slap, Round Flats, Funk Filter, Growl Filter, Phone-ready
  Translate) need no capture. **New; tuning in progress**: their names and values may change.

**Bass** *profile* **Calibrate.** The button shows the active bass profile. Its menu lists every profile, **No profile
(uncalibrated)**, **Calibrate new bass...**, and Rename / Delete for the active one. Profiles are kept on this
computer and shared by every open instance; they're never stored in sessions or rigs, and opening a session never
changes your profile. Switching profiles mid-song ramps smoothly. While the bass isn't calibrated, a **Calibrate**
hint next to it opens the Calibrate dialog (see [Input](#input) for what calibration does). Details: [Calibration and bass profiles](features/calibration.md).

**Full / Lite** switches an A2 capture between its two sizes. Lite sounds close and uses much less CPU (in the
project's benchmark, about 1 % of one core instead of 2.6 % for Full). It's only available for A2 captures; otherwise
the keys are greyed out and the header says "A2 only". It's the same setting as **Quality** on the Amp + Cab page.

**Settings:**

- **Light** / **Dark** theme. Dark is the default; the light theme is silver with dark glass:

  ![The editor in the light theme](images/editor-light.png)

- **Embed my capture files in sessions** (off by default, saved with each project): your own captures and IRs travel
  inside the project, up to 16 MB in total, so it opens on another computer. TONE3000 files are never embedded.
- **Sign in to TONE3000...**, **Sign out of TONE3000** and **Clear downloaded TONE3000 models...** (it asks first, and
  keeps any model an open Umbriel Bass is using).
- **Set up Umbriel...** runs the first-run setup again.
- **Developer panel** swaps the editor for a plain control for every parameter, on one scrolling screen. It's there
  for listening tests and bug reports; **Back to the editor** at its top returns.

## The window: low-end view and tuner

![The window: the sonar picture of the low end with the Split line, band levels and string ticks; the tuner on the right](images/window.png)

**Low end.** The big display is a scrolling *sonar* picture of your low end, 25 Hz to 2 kHz from left to right, newest
at the top, measured before the Comp. The clean band is tinted teal and the amp band ivory, so you see which part of
your sound goes where. The line next to **LOW END** says what the current mode does ("Clean below 150 Hz · Amp
above", "Blend: ... % amp", "Amp: everything through the capture", "DI: clean only"). Details:
[Split amp](features/split-amp.md).

- **The Split line** is where the clean low band ends and the amp band starts. Drag its handle (Shift for fine moves),
  double-click it to go back to 150 Hz, or use the arrow keys (a semitone per press). It's the same control as the
  Split knob. In Blend, Amp and DI it is drawn faint, because there is no split to set.
- **The Clean and Amp handles** set each band's level: drag up or down (the bottom is off, shown as -inf).
  Double-click resets to 0 dB. They're the same controls as Clean level and Amp level on the Amp + Cab page.
- **The string ticks** under the picture (B E A D G) show where your open strings' fundamentals sit, so you can see
  which of them stay clean below the Split. The one the tuner hears lights up.
- **Listen: Solo Clean**, **Solo Amp** and **X-ray** let you hear one part at a time. X-ray plays only the crossover
  region, where the bands meet, which makes a hollow spot easy to hear. Click to listen until you click again, or
  hold to listen only while held. Listening is never saved, and closing the editor turns it off.
- **Sum health** (the curve along the bottom of the picture, and the **SUM** line under the tuner) tells you how well
  the two bands add up, as the phase measurement predicts it: "sum within 0.1 dB", or "notch 2.4 dB" if they partly
  cancel. It reads "measuring..." while a capture is being measured, "manual phase" when you've taken a Phase control
  off Auto, and says why there's no sum in Amp and DI modes.
- **The Phase chip** (bottom right) shows how the bands were lined up when the capture loaded: **Measuring...**,
  **Locked** (they add within 1.5 dB around the Split), **OK** (a small dip), **Check** (the capture's phase changes
  with how hard you play, or the measurement failed) or **Manual**. Click it to measure again.

**Tuner.** The note with its octave, the cents (and "in tune" when you're there), the frequency in Hz and a needle
from -50 to +50 cents. It reads down to drop A on a five-string. Details: [Gate and tuner](features/gate-and-tuner.md).

- **Mute** silences the output while you tune; the meters and the tuner keep running. It's saved with the session.
  (In the standalone app, Ctrl+T.)
- **A4** is the pitch the tuner reads against: 400-480 Hz, 440 by default.

## The chain row

![The chain row: Input, the Comp and Env filter chips, Split, Amp + Cab with the clean band, EQ, the Translate chip and Output](images/chain-row.png)

The chain row is your signal path, left to right. Each **station** (Input, Split, Amp + Cab, EQ, Output) and each
effect **chip** (Comp and Env filter in the **PRE** tray before the split, Translate in the **POST** tray after EQ)
is a tab: click its name, or Tab to it and press Space, and its page opens below. The open one lights up, and its
page rises into the row around it as one tab: around a station's own controls, or around the whole tray for a chip
(the open chip is the outlined one).

On the Amp + Cab station the two bands are drawn as the signal runs: it forks on the left, the amp lane goes through
the capture, Drive and the amp level, the clean lane through Low Glue and the clean level, and they meet at the **+**
on the right. A lane that isn't playing dims: the clean lane in Amp mode, the amp lane whenever your DI is what you
hear (DI mode, Safe DI, True DI, or no capture loaded), when the lower lane reads **DI**. The dimmed knobs still work,
so you can set them before you switch back.

The knobs and keys on the row are the controls you reach for daily. They're the same settings as on the pages (move
one and the other follows), and your DAW's automation moves them too.

| Station or chip | On the row |
|---|---|
| **Input** | **Trim** and the input meter. **Calibrate**, lit in the accent colour while your bass isn't calibrated and quiet once it is |
| **Comp** chip | A lamp (on/off), the Amount in dB and a small gain-reduction bar |
| **Env filter** chip | A lamp and the selected Sound (Funk, Growl, Tuba, Subtle) |
| **Split** | The **Split** knob (it becomes **Blend** in Blend mode) and the **Mode** keys: Split, Blend, Amp, DI |
| **Amp + Cab** | The capture's name and details with an **IR** key (the cab IR on or off), **Drive** and **Amp** level on the amp band; **Low Glue** and **Clean** level on the clean band lane below, joined where the bands sum |
| **EQ** | An **ON** / **OFF** key and a small picture of the EQ curve |
| **Translate** chip | Its Amount. The lamp is lit whenever the Amount is above 0 % |
| **Output** | **Level**, the output meter, **Mute**, and the lamps: **LIMIT** (the limiter is working; greyed when it's off), **GATE** (open; only while the gate is on), **NaN: reset** (only after the NaN guard tripped), and a **SAFE DI** / **TRUE DI** badge while either is on |

If the capture or cab IR a session uses is missing, didn't load or has changed, the Amp + Cab station says so in the
warning colour ("Missing: ...", "Didn't load: ...", "Changed since saved"); its page has the fixes.

### How pages work

Each page has a title and a line saying what it does, then its controls in sections, and a graph on the right. The
`<` and `>` keys at the top right walk to the previous and next station in the chain. Pages that have less-used
settings have a **MORE** key at the bottom left: it folds those settings over the graph, and a summary line next to it
lists their current values. **MORE** shows a dot when anything inside it is away from its default. Only the open page
updates; the others rest. On/off keys (the **ON** key next to a page's title, Mute, Gate, Safe DI, True DI and the
like) read **ON** with their lamp lit while on, and **OFF** while off; the name above the key says what it switches.

## The pages

### Input

![The Input page](images/page-input.png)

| Control | What it does |
|---|---|
| **Trim** + meter | How hard your bass hits Umbriel Bass (-24 to +24 dB). Aim for your loudest notes around -12 to -6 dBFS on the meter, never clipping |
| **Calibration** | The bass profile picker (the same list as the header's), a line saying whether this bass is calibrated and at what level, and **CALIBRATE** / **CALIBRATE AGAIN** |
| **Sub HPF** | The rumble filter at the very start: 20, 24, 30 or 35 Hz (24 Hz by default). A DC blocker is always on after it |
| Graph | Your input level over the last three seconds, with a line at your loudest note |

**Calibrate** opens the Calibrate dialog: say whether your bass is passive or active, play your loudest note for
about two seconds, then play normally for ten seconds (or skip that part), name the bass and **Save**. If the note was
too quiet, too hot or missing, it tells you and offers **Try again**.

Why calibrate: every bass is louder or quieter than the next. Calibration saves a *bass profile* so that Comp Amount
means "this many dB off your loudest note", Low Glue works on your low end, the Env filter's Sweep opens fully when you
play hardest, and Drive's 0 dB point is the same on every bass. Rigs then sound the same whichever bass you plug in.
Until you calibrate, Umbriel Bass assumes your loudest note sits at -12 dBFS. The trim counts as part of the bass: if you
change it after calibrating, the levels move with it. See [Calibration and bass profiles](features/calibration.md).

### Comp

![The Comp page](images/page-comp.png)

A pedal-style compressor in front of the amp. It's off in a fresh instance. Details: [Comp](features/comp.md).

| Control | What it does |
|---|---|
| **On** | Switches the Comp on (the same as the chip's lamp) |
| **Amount** | How much your loudest note is turned down, 0-20 dB (6 dB by default) |
| **Mix** | Blends the dry signal back in (100 % is fully compressed) |
| **Low Guard** + **Guard freq** | Keeps low B from pumping the compressor: the detector hears less below the Guard frequency (80 Hz by default) |
| **GR** | The gain reduction right now |
| **Style** | **Smooth** (opto-like, the default), **Punch** (FET-like) or **Clean** (VCA-like) |
| MORE | **Ratio** (up to Limit), **Knee**, **Attack**, **Release**, **Auto release**, **SC listen** (hear what the compressor listens to), **Auto gain** (on by default: switching the Comp on keeps the level about the same), **Output**, and a **Style defaults** key that writes the chosen Style's ratio, knee, attack and release into these controls |
| Graphs | **Transfer**: what comes out for what goes in, relative to your loudest note, with the live reduction marked. **Gain reduction** over the last three seconds |

### Env filter

![The Env filter page](images/page-envfilter.png)

An envelope filter: the harder you dig in, the further it opens. It sits after the Comp and before the split, so both
bands hear it. Off in a fresh instance. Details: [Envelope filter](features/envelope-filter.md). **New; tuning in
progress** (the four Sounds are starting values, being tuned by ear on active and passive basses).

| Control | What it does |
|---|---|
| **On** | Switches the filter on (the same as the chip's lamp) |
| **Sound** | A starting point: **Funk** (the quack, a band-pass), **Growl** (a deep low-pass), **Tuba** or **Subtle**. Each key draws its filter's shape. Picking a Sound sets the other controls, as if you'd turned each one |
| **Sweep** | How far it opens when you play hardest, up to 5 octaves |
| **Cutoff** | Where the filter rests when you aren't playing |
| **Resonance** | The peak at the cutoff (0-8) |
| **Mix** | Blends the dry signal back in |
| MORE | **Voicing**, **Slope**, **Envelope** (Smooth, Fast or Manual; **Attack** and **Release** work only in Manual), **Direction** (up or down), **Sensitivity**, **Curve**, **Detector** (your playing, or after the Comp), **Det. low cut** (60 Hz by default, so low B opens the filter as far as the high strings), **Saturation**, **Bass keep** and **Output**. The summary line shows the ones that change the sound most |
| Graphs | **Response**: the filter at rest, fully open, and now (the live cutoff). **Cutoff over time**: the last three seconds |

Automating Sound from your DAW changes only the label; to change the sound from automation, automate the knobs.

### Split

![The Split page](images/page-split.png)

The split keeps your low end clean however hard the amp is driven. Details: [Split amp](features/split-amp.md).
**New; tuning in progress** (the default Split, Low Glue and fizz settings, and auto phase-match, are being checked by
ear with real captures).

| Control | What it does |
|---|---|
| **Mode** | How the clean and amp sides combine (table below) |
| **Phase** | The Phase chip (as in the window) and **RE-ALIGN**: every Phase control back to Auto, and the capture measured again |
| **Split** | Where the clean band hands over to the amp, 50-1000 Hz (150 Hz by default). The same control as the line in the window |
| **Blend** | "More clean or more amp" in every mode. In Split it only turns one band down (by up to 12 dB), so it can never clip. In Blend mode it's a straight mix from clean only (0 %) to capture only (100 %) |
| **Level lock** | On by default: keeps every mode and Blend setting at the same loudness, so switching changes the tone, not the volume |
| **Clean LPF**, **Amp HPF** | Blend mode only (greyed otherwise): a low-pass on the clean side and a high-pass on the amp side |
| MORE | **Slope** (LR4, the default, or LR2), **Overlap**, and the phase controls **Polarity**, **Rotate auto** + **Rotate**, **Delay auto** + **Fine delay**. While Auto, Rotate and Fine delay show the value Auto chose; grabbing one starts from that value and turns it Manual, so nothing jumps |
| Graph | **Band split**: the two bands around the Split and the predicted sum |

| Mode | What you hear |
|---|---|
| **Split** | Clean below the Split, the capture above it (the default once a capture loads) |
| **Blend** | Clean and capture both full range, mixed like a dry/wet knob |
| **Amp** | The capture alone, full range, as it was captured |
| **DI** | Your clean bass; the capture keeps running silently |

A fresh instance starts in DI. Loading your first capture switches to Split once; after that the mode is yours. With
no capture loaded every mode plays your DI. Switching modes is a short crossfade, with no click.

### Amp + Cab

![The Amp + Cab page](images/page-ampcab.png)

The capture on the amp band, the cab, and the clean band beside them. Details: [Amp and cab](features/amp-and-cab.md)
and [Split amp](features/split-amp.md).

| Control | What it does |
|---|---|
| **Drive** | Pushes the capture harder or softer (-24 to +24 dB). The level after the capture is compensated, so Drive changes the grit, not the volume |
| **Grunt**, **Attack** | A low shelf (around 250 Hz) and a high shelf (around 2.5 kHz) into the capture |
| **Amp level** | The amp band's level (the Amp handle in the window) |
| **Low Glue** + GR | Gently levels the clean low band (30 % by default; 0 % turns it off), with its gain reduction |
| **Clean level** | The clean band's level (the Clean handle in the window) |
| **IR** | Switches the loaded cab IR on and off without unloading it |
| **Cab on** | **High band** (the cab on the amp band only, the default) or **Whole rig** |
| **Fizz auto**, **Fizz** | A low-pass that tames fizz on the amp band. Auto puts it at 5.5 kHz when no cab IR is playing and takes it out when one is; turn Auto off to set it yourself (20 kHz and up is off) |
| **Quality** | Full or Lite, for A2 captures (the same as the header's Full / Lite) |
| **Capture** card | The capture's name and details, **LOAD...** a NAM capture (`.nam`, A1 or A2), **CLEAR** to empty the slot, and the **TONE3000** button (see [TONE3000](#tone3000)) |
| **Cab IR** card | **LOAD...** a cab impulse response (`.wav`, mono or stereo, any sample rate, up to 3 s) and **CLEAR** |
| MORE | **Level match** (on by default): brings captures to a similar loudness, so you judge tone, not volume. Captures without loudness data play as they are |
| Graph | **Amp voicing**: Grunt, Attack and the Fizz low-pass around the capture |

Changing a capture or IR while you play fades over 30 ms, with no click and no dropout. A damaged file is refused with
a plain reason (for example "This capture's file is damaged (truncated weights)") and whatever was playing keeps
playing. Files up to 16 MB load.

### EQ

![The EQ page](images/page-eq.png)

A preamp-style EQ after the bands sum. It starts flat, so it changes nothing until you turn a knob. Details:
[Bass EQ](features/bass-eq.md).

| Control | What it does |
|---|---|
| **On** | Switches the EQ on (the same as the station's ON) |
| **1 Bass** + **Corner** | A low shelf, ±15 dB, with its corner at 40, 80 or 100 Hz |
| **2 Low-mid** | **Gain**, **Freq** (150 Hz-1 kHz) and **Q** (width) |
| **3 High-mid** | **Gain**, **Freq** (500 Hz-4 kHz) and **Q** |
| **4 Treble** | A high shelf at about 4 kHz |
| **Curve** | The EQ's exact response with four numbered points. Drag a point up or down for its gain and sideways for its frequency (the Bass corner snaps to 40/80/100 Hz; Treble's corner is fixed). From the keyboard: 1-4 pick a point, Up/Down nudge its gain (Shift for small steps), Left/Right its frequency. Faintly behind the curve, a live spectrum of what comes out of the EQ, so you see what a boost does to your playing |

### Translate

![The Translate page](images/page-translate.png)

Details: [Translate](features/translate.md). **New; tuning in progress** (the default Amount and harmonic range are
being chosen by ear).

| Control | What it does |
|---|---|
| **Amount** | Adds harmonics of the notes you play, so your low end can be heard on phones and laptop speakers that can't play it (0-100 %, default 0 %). At 0 % nothing is added; there's no separate on/off |
| **Range** | The harmonics' upper limit (600 Hz-4 kHz) |
| **Character** | From warm, through octave-up, to hollow |
| **Phone preview (hold)** | Plays the output through a phone-speaker simulation while you hold it (mouse button or Space). It's off when you let go, and never saved. **While it's held it changes what your DAW records and renders**, and the note under it says so |
| **... % audible on phone** | How much of your sound survives on a phone, with a bar |
| Graph | **On a phone**: the phone speaker the preview uses, the range a phone can't play, your Split, and how high Translate adds |

Translate listens to the clean band and adds its harmonics after the EQ; they follow the gate, so they never ring on
after it closes.

### Output

![The Output page](images/page-output.png)

Details: [Output limiter and safety](features/output-limiter.md) and [Gate and tuner](features/gate-and-tuner.md).

| Control | What it does |
|---|---|
| **Level** + meter | The output level (-40 to +12 dB) |
| **Mute** | Silences the output |
| **Gate** + **Threshold** | The noise gate (off by default; threshold -60 dB). It listens to your bass before the Comp and closes the whole sound together, Translate included, without chopping low notes. **Gate open** lights while it's open |
| **Limiter** | On by default: keeps the output at or below -1 dBFS, with no added latency. **Limiting** lights while it's working |
| **NaN guard** | Lights for a few seconds ("NaN: capture reset") if something in the chain produced a broken signal: the output mutes instantly and the capture resets and comes back by itself |
| **Safe DI** | The emergency switch: fades out the capture and bypasses the Comp, so you're back on a clean bass if a capture or setting sounds wrong. The cab, gate, EQ and limiter stay in |
| **True DI** | Your bass with nothing but the input trim, the sub filter, the DC blocker and the output safety (limiter, NaN guard, Level, Mute). It wins over Safe DI |
| MORE | The gate's **Hysteresis**, **Release** and **Range** |
| Graph | **Output level** over the last three seconds, after the limiter |

## The standalone app

`Umbriel Bass.exe` is a practice rig you can plug straight into. It shows the same editor, with a title bar above it.
Details: [Standalone practice rig](features/standalone.md).

- **Audio settings:** **Options > Audio/MIDI Settings**. Pick ASIO if your interface has it, for the lowest latency.
  The app starts with its input muted to avoid feedback: untick **Mute audio input** to play. Your choice is saved
  straight away.
- **Input picker** in the title bar chooses which input your bass is on. If that input stays silent for a few
  seconds, the title bar asks "No signal on Input N: is your bass on another input?".
- **Safe DI** (Ctrl+D), **True DI** (Ctrl+I) and **Tuner Mute** (Ctrl+T) are one click away in the title bar.
- **Missing interface:** if the interface you used last isn't there, a yellow strip says so and what's playing
  instead.
- **Autosave and crash recovery:** the app saves your settings a few seconds after you change something. After a
  crash, the next launch restores them and says "Recovered your session from <time>". After a normal close it simply
  opens as you left it.
- Only one copy runs at a time; starting it again brings the open window to the front.

## Sessions and missing files

Your DAW saves Umbriel Bass's settings with the project, and they come back exactly as you left them. Which page was open
isn't part of the project (each open Umbriel Bass remembers its own while the DAW runs), so it never changes the sound.
Details: [Session recall](features/session-recall.md).

Every capture and IR you load is also copied into Umbriel Bass's local store (`%APPDATA%\Umbriel Audio\Umbriel Bass\models`),
so a project still finds its files after you move, rename or delete the originals. If a file can't be found anywhere:

- The project still opens and the rest of the rig keeps playing (an empty capture slot passes your DI through).
- The Amp + Cab station on the chain row says "Missing: ..." in the warning colour. On the Amp + Cab page, the card
  shows the saved file name in the warning colour, with **Locate...** (pick the file yourself; you're told if it isn't
  the same file the project was saved with) and **Reconnect** (look again, for example after plugging a drive back
  in).
- The project keeps remembering the file, so nothing is lost if you save before fixing it.

If the file at the saved path has *changed* since the project was saved, it plays with a **CHANGED** badge, and the
card offers **Locate...** and **Use this file** (accept the new file as the project's).

## TONE3000

Optional. Details: [TONE3000 browse](features/tone3000.md). **New**: this feature is still being tried with real
accounts.

1. Click **TONE3000** on the Capture card (Amp + Cab page). If you're not signed in, a short TONE3000 page explains
   the service first; click **Continue to TONE3000**.
2. Your browser opens TONE3000. Sign in with your free account and pick a capture. Umbriel Bass waits ("Waiting for
   browser...", with Cancel).
3. Back in Umbriel Bass, you see the tone's title, creator, gear type, format and licence, and a model selector (the first
   A2 model of the pack is chosen if there is one). Click to download; there's a progress bar and Cancel.
4. The capture plays. The card shows its title and creator, and an **Open on TONE3000** link.

A project remembers which tone and model you used. If the file isn't on the computer any more, the card offers
**Download again** (signed in), **Sign in to restore** (signed out) or **Find a replacement** (the tone was made
private or deleted). Offline, it shows the usual **Locate...** / **Reconnect** card with the reference kept.

TONE3000 files are never embedded in projects, so sharing a project never shares someone else's capture. Builds
without a TONE3000 publishable key show the button disabled and "TONE3000 isn't configured in this build"; see the
[README](../README.md#tone3000).

## Troubleshooting

**No sound**

- Standalone: open **Options > Audio/MIDI Settings**, check the output device, and untick **Mute audio input**. Check
  the title bar's **Input** picker: the "No signal on Input N" hint means your bass is on another input.
- Check **Mute** on the Output station and **Mute** under the tuner (Tuner Mute; in the standalone also the title
  bar's Tuner Mute).
- Watch the Input meter on the chain row. If it doesn't move, the problem is before Umbriel Bass: the DAW track's input,
  arming or monitoring, or the interface.
- If the gate is on, check its threshold on the Output page: a quiet bass may never open it.
- If the **NaN: reset** lamp lit up on the Output station, a capture misbehaved. Umbriel Bass resets it by itself; if it
  keeps happening, try **Safe DI** and another capture.
- A Capture card showing **Locate...** / **Reconnect** has no file: see
  [Sessions and missing files](#sessions-and-missing-files).

**It sounds wrong or thin**

- Check the **Mode** keys on the Split station: DI plays no capture at all, Amp plays no clean band.
- Make sure no **Listen** key (Solo Clean, Solo Amp, X-ray) is latched in the window.
- A **SAFE DI** or **TRUE DI** badge on the Output station means a bypass is on.
- If the **SUM** line reads "notch" and the low mids sound hollow, click the Phase chip to measure again, or press
  **RE-ALIGN** on the Split page.

**Latency**

- At a 48 kHz session Umbriel Bass adds no latency. At other rates it converts to 48 kHz and back, which adds a small fixed
  delay that it reports to your DAW, so recordings line up. A capture trained at a rate other than 48 kHz adds its
  own small delay while it's loaded, also reported. The footer shows the latency Umbriel Bass reports.
- What you *feel* while playing is mostly your interface's buffer size. In the standalone, use ASIO and a small
  buffer (64 or 128 samples); in a DAW, lower the buffer while tracking. See [the FAQ](FAQ.md#what-about-latency).

**Crackles or high CPU**

- Switch to **Lite** in the header (A2 captures): it uses much less CPU and sounds close. The footer's CPU reading
  shows the difference.
- Raise the buffer size in the standalone's audio settings or your DAW.
- On a CPU without AVX2 the plugin won't load at all; see the [system requirements](../README.md#get-it).

**"Windows protected your PC"**

The builds aren't code-signed yet, so SmartScreen warns about the installer and the standalone app. Click **More
info**, then **Run anyway**. Only do this for files you downloaded from this project's Releases page; to be sure,
compare them with that release's `SHA256SUMS.txt` (see [Get it](../README.md#get-it)).

**The plugin doesn't show up in my DAW**

- Check the files are in `C:\Program Files\Common Files\VST3` (`Umbriel Bass.vst3`) or
  `C:\Program Files\Common Files\CLAP` (`Umbriel Bass.clap`), then rescan plugins.
- Not every host loads CLAP plugins; use the VST3 if yours doesn't list it.
- If it shows up but won't load, check your CPU supports AVX2.

**I can't find a setting**

- Every setting lives on its station's page; the rare ones are under **MORE**. Click the station or chip on the chain
  row that does the job, or walk the pages with `<` `>`.
- **Settings > Developer panel** lists every parameter as a plain control.

**Resetting the setup**

- **Settings > Set up Umbriel...** runs the setup again any time.
- To start completely fresh, close every Umbriel Bass instance and rename `%APPDATA%\Umbriel Audio\Umbriel Bass` (keep it
  as a backup: it holds your rigs, bass profiles and the copies of your captures). The next open behaves like a new
  computer and shows the setup.

Still stuck? Open a [bug report](https://github.com/umbriel-audio/umbriel-bass/issues/new?template=bug_report.yml)
with your host, version, sample rate and buffer size.
