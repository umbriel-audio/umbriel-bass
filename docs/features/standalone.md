---
id: standalone
name: Standalone practice rig
status: shipped
since: 2026-10-29
last-verified: 2026-10-30
---

# Standalone practice rig

## What it does

The standalone app is a practice rig you can just plug into. It remembers your audio interface, driver (ASIO or
Windows Audio), sample rate and buffer size, and tells you plainly when that interface isn't there instead of going
quiet. It autosaves your settings every few seconds while you play, so if the app or the PC crashes you get your
session back next time, with a note saying when it's from. Safe DI, True DI and Tuner Mute are one click away in the
title bar (Ctrl+D, Ctrl+I, Ctrl+T), and an **Input** picker next to them chooses which input of your interface the
bass is on, with a hint when that input has been silent for a few seconds.

## Why it's built this way

- **A practice rig, not a demo of the plugin.** Players open the standalone to play: it should come back exactly as
  they left it, survive a crash, and never leave them guessing why there's no sound.
- **Never lose more than a few seconds, never trust a damaged file.** Every autosave is written to a temporary file and
  then moved into place, with the copy before it kept, and each is checked before it's restored. A damaged autosave
  falls back to the copy before it, then to default settings, never a crash.
- **Don't get stuck in a crash loop.** If a recovered session crashes again straight away, the next launch starts from
  default settings rather than restoring the same thing again.
- **The switches are the plugin's own parameters.** Safe DI and Tuner Mute in the title bar flip the same parameters
  as the controls in the editor and host automation, so there's one source of truth and the editor follows.
- **Pick the input you plugged into.** JUCE opens an interface's first input by default, so a bass on input 2 was
  silent (the maintainer's first play). The plugin has one mono input, so the picker selects exactly one input and
  the choice is saved with the device setup.
- **Your choice of interface survives an unplugged cable.** If the saved interface is missing, the app plays through
  the default device for now but keeps your choice, so plugging the interface back in and restarting brings it back.

## How it works

- **Audio settings:** Options > Audio/MIDI Settings, as before. The choice is saved as soon as you change it, not only
  when the app closes.
- **Missing interface:** a yellow strip says which device wasn't found and what is playing instead; if nothing could
  be opened, it says so and points to the audio settings. Dismiss it with the button on the right.
- **Autosave:** about once a second the app checks whether anything changed; if so it saves, at most every 3 seconds.
  Nothing is written while you just play.
- **Crash recovery:** after a crash the next launch restores the newest good autosave and shows "Recovered your session
  from <time>". After a normal close there's no prompt: the app opens as you left it. Closing saves your session
  first and clears the "running" marker only at the very end, so a crash or hang while the audio driver closes still
  recovers what you had, not an older save.
- **Safe DI** (Ctrl+D) bypasses Comp and the amp capture; **True DI** (Ctrl+I) plays your bass through trim, sub
  filter and limiter only; **Tuner Mute** (Ctrl+T) silences the output while you tune. The title-bar buttons light up
  when they're on, and a button is greyed out if the build doesn't have its switch.
- **Input picker:** "Input 1", "Input 2", ... for the open device's inputs (with the driver's channel name when it
  says more). The choice is saved with the device and restored at the next launch; picking another device lists its
  inputs.
- **No signal hint:** if the chosen input stays below -60 dBFS for 4 seconds while the device runs, the title bar says
  "No signal on Input N: is your bass on another input?". Any signal hides it at once. The title bar lays the switches,
  picker and hint out around the window title: the hint takes the space after the picker and the title is drawn only
  in what's left (hidden while the hint shows if it wouldn't fit), so nothing overlaps at any window width.
- **Input mute:** the standalone still starts with its input muted to avoid feedback, as before. Untick "Mute audio
  input" in the audio settings to play.
- **Where files live:** `%APPDATA%\Umbriel Audio\Umbriel Bass\standalone\` (settings, two autosaves and a marker that
  exists while the app runs). Settings from earlier builds are copied over on first launch.
- Only one copy of the app runs at a time; starting it again brings the open window to the front.
- `--state-dir <folder>` on the command line keeps settings and autosaves in another folder (for testing).

## Proof

- Tests (category Standalone, `UmbrielBassTests Standalone`): "Autosave writes only when the state changed, at most
  once per interval"; "A failed autosave write keeps the existing file intact" (simulated failure of the temp write
  and of the final move: the newest autosave stays byte-for-byte unchanged); "Unclean exit: recovery restores the
  newest valid autosave"; "Recovery orders autosaves by sequence, not by file name"; damaged, truncated and
  processor-rejected newest autosave → the previous copy; "Both autosaves damaged: start from defaults, no crash";
  "Clean exit: no recovery prompt next launch"; "Clean exit: the marker outlives the teardown, which sees the final
  state already on disk"; "A crash while closing the audio device recovers the final state, not the last clean save";
  "A failed settings save at exit keeps the marker, so the autosave is recovered"; "A recovered session that reached
  its clean exit isn't treated as a crash loop"; the crash-loop guard; "Device setup XML round-trips in
  AudioDeviceManager's format"; "Missing saved device: fall back with a readable notice"; "Safe DI and Tuner Mute
  switches flip their parameters through the APVTS"; "Input picker: one item per device input, named Input 1, Input 2,
  ..."; "Input picker: the selection goes into the device setup and survives its saved XML"; "No-signal hint: shown
  after a few seconds of silence while the device runs, gone with signal"; "Title bar: Safe DI, True DI and Tuner Mute
  switches, True DI flips trueDi"; "Title bar: switches, input picker, hint, title and window buttons never overlap, at
  any width" (a real DocumentWindow's buttons, every 53 px from the minimum to the maximum width, without the hint
  and with the shortest and longest hint; at the minimum width the picker keeps its width, the whole title fits and
  the hint is squeezed at most to 70 %). Mutation-checked: drawing the title from JUCE's default x = 6 fails
  (Options, switches and picker overlap the title), and not reserving the hint's space fails (hint overlaps title).
- Input picker mutation-checked: keeping JUCE's default channels instead of the explicit one fails 3 checks ("an
  explicit choice, not JUCE's default", "switching back clears Input 2", and the picked input is no longer the one
  reported as selected).
- Mutation-checked: always picking the newest file (7 failures), writing in place instead of via the temp file (7),
  no minimum interval (5), keeping the marker on a clean exit (3), no crash-loop guard (3), treating any device as the
  saved one (2), a toggle that doesn't change the value (2); at exit: removing the marker with the final flush (8),
  before the teardown (4), despite a failed settings save (3), keeping a "recovering" marker through the flush (2).
- Smoke test of the shipped `Umbriel Bass.exe` with `--state-dir`: launch → autosave written and marker "running";
  killed → relaunch restores the autosave with the recovery notice; closed normally → marker removed.
- The 1-hour glitch-free run at 64 samples / 48 kHz is a separate nightly soak test, not part of this feature yet.

## Listening sign-off

n/a (non-tonal feature)

## Changelog

- 2026-10-29 — Device memory with a missing-device notice, autosave with crash recovery, Safe DI and Tuner Mute in
  the title bar; the running marker is cleared only after the exit teardown and settings save (96601fb).
- 2026-10-30 — Input picker (saved with the device setup) and "no signal on this input" hint; True DI button in the
  title bar (uncommitted).
- 2026-10-30 — Title-bar layout fix: the input picker and no-signal hint no longer overlap the centred window
  title; the title is drawn in the space the controls leave (uncommitted).
