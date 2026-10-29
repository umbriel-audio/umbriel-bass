---
id: standalone
name: Standalone practice rig
status: shipped
since: 2026-10-29 (uncommitted)
last-verified: 2026-10-29
---

# Standalone practice rig

## What it does

The standalone app is a practice rig you can just plug into. It remembers your audio interface, driver (ASIO or
Windows Audio), sample rate and buffer size, and tells you plainly when that interface isn't there instead of going
quiet. It autosaves your settings every few seconds while you play, so if the app or the PC crashes you get your
session back next time, with a note saying when it's from. Safe DI and Tuner Mute are one click away in the title bar,
or Ctrl+D and Ctrl+T.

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
- **Safe DI** (Ctrl+D) bypasses Comp and the amp capture; **Tuner Mute** (Ctrl+T) silences the output while you tune.
  The title-bar buttons light up when they're on.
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
  switches flip their parameters through the APVTS".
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
  the title bar; the running marker is cleared only after the exit teardown and settings save (uncommitted).
