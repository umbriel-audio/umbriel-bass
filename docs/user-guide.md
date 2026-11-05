# Umbriel Bass user guide

This guide walks through the panel the way your signal sees it, then the header, the standalone app, sessions,
TONE3000 and what to do when something goes wrong. For how each feature is built and tested, follow the links to the
[feature registry](features/README.md).

Some features are new and their sounds are still being tuned by ear. They're marked **New; tuning in progress**:
they work and are tested, but their default values may change in a later release.

## Contents

- [The panel at a glance](#the-panel-at-a-glance)
- [Input and Calibrate](#input-and-calibrate)
- [The hero display: Split line, levels and Listen](#the-hero-display-split-line-levels-and-listen)
- [Split: modes, Blend, Drive and Low Glue](#split-modes-blend-drive-and-low-glue)
- [Amp: capture and cab](#amp-capture-and-cab)
- [Comp](#comp)
- [Env filter](#env-filter)
- [EQ](#eq)
- [Output: level, gate, Safe DI and True DI](#output-level-gate-safe-di-and-true-di)
- [Extras: Translate and Phone preview](#extras-translate-and-phone-preview)
- [The header: rigs, bass profiles, Quality, Settings, Dev panel](#the-header-rigs-bass-profiles-quality-settings-dev-panel)
- [The standalone app](#the-standalone-app)
- [Sessions and missing files](#sessions-and-missing-files)
- [TONE3000](#tone3000)
- [Troubleshooting](#troubleshooting)

## The panel at a glance

| Row | Left to right |
|---|---|
| Header | Rig `<` name `>` and **Save** · Bass profile · **Quality** · **Settings** · **Dev panel** |
| Top | **Input** · the hero display (sonar, Split line, tuner) · **Output** |
| Middle | **Comp** · **Split** · **Amp** · **EQ** |
| Bottom | **Env filter** · **Extras** |

Most modules have an **Advanced** button in their title bar that opens a drawer under the panel with the less-used
settings. One drawer is open at a time, and a drawer button shows a dot when something inside it is away from its
default.

The signal runs: input trim and calibration → sub filter → Comp → Env filter → the split (clean band with Low Glue;
amp band with Grunt/Attack, Drive, the capture and the cab) → sum → gate → EQ → Translate → limiter → Output.

Everything works from the keyboard: Tab moves through the controls in signal order; arrows move a knob (Shift for
fine steps), Page Up/Down move it further and Home/End go to the ends. Drag the editor's corner to resize it; it
reopens at the size and theme you left it.

## Input and Calibrate

- **Trim** sets how hard your bass hits Umbriel. Aim for your loudest notes around -12 to -6 dBFS on the meter, never
  clipping.
- **Calibrate** opens the Calibrate dialog: say whether your bass is passive or active, play your loudest note for
  about two seconds, then play normally for ten seconds (or skip that part), name the bass and **Save**. If the note
  was too quiet, too hot or missing, it tells you and offers **Try again**.
- **Advanced:** **Sub HPF**, the rumble filter at the very start (20, 24, 30 or 35 Hz; 24 Hz by default).

Why calibrate: every bass is louder or quieter than the next. Calibration saves a *bass profile* so that Comp
Amount means "this many dB off your loudest note", Low Glue works on your low end, and Drive's 0 dB point is the same
on every bass. Rigs then sound the same whichever bass you plug in. Until you calibrate, Umbriel assumes your loudest
note sits at -12 dBFS, and the header shows a **Calibrate** hint. The trim counts as part of the bass: if you change
it after calibrating, the levels move with it. See [Calibration and bass profiles](features/calibration.md).

## The hero display: Split line, levels and Listen

The big display shows your low end as a scrolling *sonar* picture (25 Hz to 2 kHz), measured before the Comp.

- **The Split line** is where the clean low band ends and the amp band starts. Drag it (Shift for fine moves),
  double-click it to go back to 150 Hz, or use the arrow keys (a semitone per press). It's the same control as the
  Split knob. The ticks under the picture (B E A D G) show where your open strings' fundamentals sit; the one the
  tuner hears lights up.
- **The Clean and Amp handles** set each band's level: drag up or down (the bottom is off). Double-click resets to
  0 dB.
- **SUM** tells you how well the two bands add up at the current Split, as the phase measurement predicts it: for
  example "sum within 0.1 dB", or "notch 2.4 dB" if they partly cancel. A small curve shows the same along the Split
  range.
- **Solo Clean**, **Solo Amp** and **X-ray** let you hear one part at a time. X-ray plays only the crossover region,
  where the bands meet, which makes a hollow spot easy to hear. Click to listen until you click again, or hold to
  listen only while held. Listening is never saved, and closing the editor turns it off.
- **The tuner** shows the note, cents and Hz. It reads down to drop A on a five-string.

## Split: modes, Blend, Drive and Low Glue

The split keeps your low end clean however hard the amp is driven. Details: [Split amp](features/split-amp.md).
**New; tuning in progress** (the default Split, Low Glue and fizz settings, and auto phase-match, are being checked by
ear with real captures).

- **Mode** picks how the clean and amp sides combine:

  | Mode | What you hear |
  |---|---|
  | **Split** | Clean below the Split line, the capture above it (the default once a capture loads) |
  | **Blend** | Clean and capture both full range, mixed like a dry/wet knob |
  | **Amp** | The capture alone, full range, as it was captured |
  | **DI** | Your clean bass; the capture keeps running silently |

  A fresh instance starts in DI. Loading your first capture switches to Split once; after that the mode is yours.
  With no capture loaded every mode plays your DI. Switching modes is a short crossfade, with no click.
- **Split** (50-1000 Hz, default 150 Hz): the same control as the line in the display.
- **Blend** means "more clean or more amp" in every mode. In Split it only turns one band down (by up to 12 dB), so it
  can never clip. In Blend mode it's a straight mix from clean only (0 %) to capture only (100 %).
- **Drive** (-24 to +24 dB) pushes the capture harder or softer. The level after the capture is compensated, so Drive
  changes the grit, not the volume.
- **Low Glue** (default 30 %) gently levels the clean low band. 0 % turns it off.
- **The Phase chip** shows how the bands were lined up when the capture loaded: **Measuring...**, **Locked** (they add
  within 1.5 dB around the Split), **OK** (a small dip), **Check** (the capture's phase changes with how hard you
  play, or the measurement failed) or **Manual**. Click it to measure again.
- **Level lock** (Advanced, on by default) keeps every mode and Blend setting at the same loudness, so switching
  changes the tone, not the volume.
- **Advanced:** **Slope** (LR4 default, or LR2), **Overlap**, **Clean level** and **Amp level** (the same as the
  handles), **Grunt** (low shelf) and **Attack** (high shelf) into the capture, **Cab on** (the amp band only, the
  default, or the whole rig), **Fizz auto** / **Fizz** (a low-pass on the amp band when no cab is loaded), **Level
  lock**, **Clean LPF** and **Amp HPF** (Blend mode only), and the phase controls **Polarity**, **Rotate** and **Fine
  delay**, each with its own Auto switch. Grabbing Rotate or Fine delay starts from the value Auto chose, so nothing
  jumps.

## Amp: capture and cab

Details: [Amp and cab](features/amp-and-cab.md).

- **Capture** card: **Load...** a NAM capture (`.nam`, A1 or A2), **Clear** to empty the slot, and the TONE3000
  button (see [TONE3000](#tone3000)). The card shows the file name and the capture's details.
- **Cab IR** card: **Load...** a cab impulse response (`.wav`, mono or stereo, any sample rate, up to 3 s) and
  **Clear**. **Cab IR** switches the loaded IR on and off without unloading it.
- **Advanced:** **Level match** (on by default) brings captures to a similar loudness, so you judge tone, not volume.
  Captures without loudness data play as they are.

Changing a capture or IR while you play fades over 30 ms, with no click and no dropout. A damaged file is refused with
a plain reason (for example "This capture's file is damaged (truncated weights)") and whatever was playing keeps
playing. Files up to 16 MB load.

## Comp

A pedal-style compressor in front of the amp. It's off in a fresh instance. Details: [Comp](features/comp.md).

- **Comp** switches it on. **Amount** (0-20 dB, default 6) is how much your loudest note is turned down. **Style**:
  **Smooth** (opto-like, the default), **Punch** (FET-like) or **Clean** (VCA-like). **Mix** blends in the dry
  signal. **Low Guard** (on by default) stops low B from pumping the compressor. The GR meter shows gain reduction.
- **Advanced:** Guard freq, Ratio, Knee, Attack, Release, Auto release, SC listen (hear what the compressor listens
  to), Auto gain (on by default: switching Comp on keeps the level about the same), Output, and a **Style defaults**
  button that writes the chosen Style's ratio, knee, attack and release into these controls.

## Env filter

An envelope filter: the harder you dig in, the further it opens. It sits after the Comp and before the split, so
both bands hear it. Off in a fresh instance. Details: [Envelope filter](features/envelope-filter.md).
**New; tuning in progress** (the four Sounds are starting values, being tuned by ear on active and passive basses).

- **Env filter** switches it on. **Sound** loads a starting point: **Funk** (the quack), **Growl** (synthy growl),
  **Tuba** or **Subtle**. Picking a Sound sets the other knobs, as if you'd turned each one.
- **Sweep** (how far it opens, up to 5 octaves), **Cutoff** (where it starts), **Resonance** and **Mix**.
- **Advanced:** Voicing, Slope, Envelope (Smooth, Fast or manual Attack/Release), Direction (up or down),
  Sensitivity, Curve, Detector (your playing, or after the Comp), Det. low cut, Saturation, Bass keep and Output.

Calibrating your bass makes the Sweep relative to your loudest note, so the filter opens fully when you play hardest.
Automating Sound from your DAW changes only the label; to change the sound from automation, automate the knobs.

## EQ

A preamp-style EQ after the amp and cab. It starts flat, so it changes nothing until you turn a knob. Details:
[Bass EQ](features/bass-eq.md).

- **EQ** on/off, **Bass** (shelf, ±15 dB), **Low-mid** with **LM freq** (150 Hz-1 kHz), **High-mid** with **HM
  freq** (500 Hz-4 kHz), **Treble** (shelf at 4 kHz).
- **Advanced:** Bass freq (40, 80 or 100 Hz), LM Q and HM Q.

## Output: level, gate, Safe DI and True DI

Details: [Output limiter and safety](features/output-limiter.md) and [Gate and tuner](features/gate-and-tuner.md).

- **Output** level and meter. The lamps next to the meter show when the **Limiter** is working, when the gate is
  open (**Gate open**) and when the **NaN guard** has tripped.
- **Gate** switches the noise gate on (off by default). It listens to your bass before the Comp and closes the whole
  sound together, Translate included, without chopping low notes.
- **Mute** silences the output.
- **Safe DI** is the emergency switch: it fades out the capture and bypasses the Comp, so you're back on a clean bass
  if a capture or setting sounds wrong. The cab, gate, EQ and limiter stay in.
- **True DI** plays your bass with nothing but the input trim, sub filter and the output safety (limiter, guard,
  Output, Mute). It wins over Safe DI.
- **Gate** drawer: Threshold (default -60 dB), Hysteresis, Release and Range.
- **Advanced** drawer: **Limiter** (on by default: keeps the output at or below -1 dBFS, with no added latency),
  **Tuner mute** (silences the output while you tune; the meters keep running) and **Tuner A4** (400-480 Hz, default
  440).

If anything in the chain ever produces a broken signal (usually a misbehaving capture), the output mutes instantly,
the capture resets and comes back by itself, and the panel shows "NaN GUARD TRIPPED" for a few seconds.

## Extras: Translate and Phone preview

Details: [Translate](features/translate.md). **New; tuning in progress** (the default Amount and harmonic range are
being chosen by ear).

- **Translate** (0-100 %, default 0 %) adds harmonics of the notes you play, so your low end can be heard on phones and
  laptop speakers that can't play it. At 0 % nothing is added.
- **Phone preview** plays the output through a phone-speaker simulation, and **On phone** reads how much of your sound
  survives on a phone. It's a monitoring aid, never saved, and off whenever the plugin opens. **While it's on it
  changes what your DAW records and renders: turn it off before you bounce.** The panel says so under the toggle.
- **Advanced:** **Range** (the harmonics' upper limit) and **Character** (warm, octave-up, to hollow).

## The header: rigs, bass profiles, Quality, Settings, Dev panel

**Rigs.** A rig is a whole sound saved under a name: every setting plus which capture and cab IR it uses. Details:
[Rigs](features/rigs.md).

- `<` and `>` step through all rigs (and wrap around). Click the rig name to open the rig browser: factory rigs and
  your own, load with a click, delete your own. **Save** keeps what you're playing as one of your rigs, and asks
  before replacing one with the same name.
- Once you change anything a rig sets, its name gets a `*`.
- Switching rigs never clicks or drops out, and lands at the level a fresh plugin with that rig would play at.
- A rig doesn't carry your bass profile, Input trim, Quality, Mute, Tuner Mute, Tuner A4, SC listen, Safe DI or True
  DI: those belong to you and your bass, so a rig sounds the same on every bass.
- Rigs point at captures; they never contain them. A rig whose capture isn't on this computer still loads, and the
  Capture card shows the missing-file actions (see [Sessions and missing files](#sessions-and-missing-files)).
- The starter rigs (DI starter, Studio DI, Punchy Fingers, Slap, Round Flats, Funk Filter, Growl Filter, Phone-ready
  Translate) need no capture. **New; tuning in progress**: their names and values may change.

**Bass profile.** Shows the active profile. Its menu lists every profile, **No profile (uncalibrated)**, **Calibrate
new bass...**, and Rename / Delete for the active one. Profiles are kept on this computer and shared by every open
instance; they're never stored in sessions or rigs, and opening a session never changes your profile. Switching
profiles mid-song ramps smoothly.

**Quality** switches an A2 capture between **Full** and **Lite**. Lite sounds close and uses much less CPU (in the project's
benchmark, about 1 % of one core instead of 2.6 % for Full). It's only available for A2 captures; otherwise the header says "A2 only".

**Settings:**

- **Light** / **Dark** theme.
- **Embed my capture files in sessions** (off by default, saved with each project): your own captures and IRs travel
  inside the project, up to 16 MB in total, so it opens on another computer. TONE3000 files are never embedded.
- **Sign in to TONE3000...**, **Sign out of TONE3000** and **Clear downloaded TONE3000 models...**.
- **Set up Umbriel...** runs the first-run setup again.

**Dev panel** swaps the designed panel for a plain control for every parameter. It's there for listening tests and
for any setting you can't find; click it again to go back.

## The standalone app

`Umbriel Bass.exe` is a practice rig you can plug straight into. Details: [Standalone practice rig](features/standalone.md).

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

Your DAW saves Umbriel's settings with the project, and they come back exactly as you left them. Details:
[Session recall](features/session-recall.md).

Every capture and IR you load is also copied into Umbriel's local store (`%APPDATA%\Umbriel Audio\Umbriel Bass\models`),
so a project still finds its files after you move, rename or delete the originals. If a file can't be found anywhere:

- The project still opens and the rest of the rig keeps playing (an empty capture slot passes your DI through).
- The card shows the saved file name in the warning colour, with **Locate...** (pick the file yourself; you're told
  if it isn't the same file the project was saved with) and **Reconnect** (look again, for example after plugging a
  drive back in).
- The project keeps remembering the file, so nothing is lost if you save before fixing it.

If the file at the saved path has *changed* since the project was saved, it plays with a **CHANGED** badge, and the
card offers **Locate...** and **Use this file** (accept the new file as the project's).

## TONE3000

Optional. Details: [TONE3000 browse](features/tone3000.md). **New**: this feature is still being tried with real
accounts.

1. Click the TONE3000 button on the Capture card. If you're not signed in, a short TONE3000 page explains the
   service first; click **Continue to TONE3000**.
2. Your browser opens TONE3000. Sign in with your free account and pick a capture. Umbriel waits ("Waiting for
   browser...", with Cancel).
3. Back in Umbriel, you see the tone's title, creator, gear type, format and licence, and a model selector (the first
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
- Check **Mute** and **Tuner mute** (Output, and its Advanced drawer) and, in the standalone, the Tuner Mute button
  in the title bar.
- Watch the Input meter. If it doesn't move, the problem is before Umbriel: the DAW track's input, arming or
  monitoring, or the interface.
- If the **NaN guard** lamp lit up, a capture misbehaved. Umbriel resets it by itself; if it keeps happening, try
  **Safe DI** and another capture.
- A slot showing **Locate...** / **Reconnect** has no file: see [Sessions and missing files](#sessions-and-missing-files).

**Latency**

- At a 48 kHz session Umbriel adds no latency. At other rates it converts to 48 kHz and back, which adds a small fixed
  delay that it reports to your DAW, so recordings line up. A capture trained at a rate other than 48 kHz adds its
  own small delay while it's loaded, also reported.
- What you *feel* while playing is mostly your interface's buffer size. In the standalone, use ASIO and a small
  buffer (64 or 128 samples); in a DAW, lower the buffer while tracking. See [the FAQ](FAQ.md#what-about-latency).

**Crackles or high CPU**

- Switch **Quality** to **Lite** (A2 captures): it uses much less CPU and sounds close.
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

**Resetting the setup**

- **Settings > Set up Umbriel...** runs the setup again any time.
- To start completely fresh, close every Umbriel instance and rename `%APPDATA%\Umbriel Audio\Umbriel Bass` (keep it
  as a backup: it holds your rigs, bass profiles and the copies of your captures). The next open behaves like a new
  computer and shows the setup.

Still stuck? Open a [bug report](https://github.com/umbriel-audio/umbriel-bass/issues/new?template=bug_report.yml)
with your host, version, sample rate and buffer size.
