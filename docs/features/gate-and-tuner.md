---
id: gate-and-tuner
name: Gate and tuner
status: shipped
since: 2026-10-23
last-verified: 2026-12-15
---

# Gate and tuner

## What it does

A noise gate that silences hum and hiss between notes without chopping low notes, and a tuner that reads down
to drop A on a five-string. **Tuner Mute** silences the output while you tune; everything else keeps running.

## Why it's built this way

- **Both listen before the compressor.** Compression changes levels, which would make the gate open and close
  in the wrong places and could pull the tuner's reading. So they hear your bass as it arrives (after input trim,
  the sub filter and the DC block).
- **The gate decides early and acts late**: it detects at the input and applies after the amp and cab, so the
  whole sound closes together. (With the split amp, this keeps the clean sub from ringing on after the amp band.)
- **The gate closes Translate too** (ruled by the maintainer, 2026-10-30): Translate's harmonics, added after the
  gate's point, get the same per-sample gains, so the clean low end never rings on after the gate closes.
- **The gate is off by default**: a fresh instance never cuts a note.
- **Tuner Mute keeps the meters and processing running**, so you can set levels silently, and comes back with a
  20 ms ramp, so unmuting never clicks.

## How it works

- Gate: **Gate** on/off (default off) · **Threshold** -96 to 0 dB (default -60) · **Hysteresis** 0-24 dB (default
  6) · **Release** 100 ms-4 s (default 250 ms) · **Range** -96 to 0 dB (default -80). The readout shows open/closed.
- Tuner: note, cents and Hz in the readout, updated about 30 times a second · **Tuner Mute** (default off) ·
  **Reference A4** 400-480 Hz (default 440). Tuner Mute is saved with the session, like Mute: a session
  saved while tuning reopens with Tuner Mute on, shown in the editor and the standalone.
- **Mute** (Output group) silences the output the same way, for any reason.

## Proof

- "Chain order: the tuner and the gate detector see the signal before Comp": with Comp squashing the signal by
  21 dB, the gate stays open and the tuner reads 55 Hz at the uncompressed level. Moving the taps after Comp
  fails both checks (mutation check).
- "Tuner mute: silent output while meters and tuner run; 20 ms unmute ramp": muted output under 1e-6, input and
  output meters above -15 dBFS on a -12 dBFS tone, the tuner still reads 41.2 Hz, and unmuting rises from silence
  to full level within 20 ms. Ignoring Tuner Mute in the engine fails it (mutation check).
- "A session saved while Tuner Mute was on reopens unmuted": restoring the saved value instead reopens the
  session silent (mutation check).
- "Gate closes Translate: closed, its harmonics drop by the Range like the note; open or off, untouched" (category
  Wiring; numbers in [Translate](translate.md)'s proof).
- "No parameter changes the latency": gate and tuner controls at both range ends leave the reported latency
  unchanged.
- Behaviour of the gate and tuner themselves: the "Gate (detector + gain applier)" and "Tuner" tests.

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."

## Changelog

- 2026-10-23 — Gate and tuner wired into the plugin (pre-compression taps, gate applied after the cab), with
  Tuner Mute, Reference A4 and a tuner readout (`c396a23`).
- 2026-10-30 — Tuner Mute is saved with the session like Mute (maintainer ruling; hosts and CLAP state checks need
  exact recall) (076ba0b).
- 2026-10-30 — The gate closes Translate too (maintainer ruling): Translate's harmonics get the gate's gains
  (e46c3b2).
- 2026-12-15 — The tuner's reading is the number with "cents" as small text after it ("-3 cents") instead of a cent
  sign, and a reading that rounds to zero shows "0", never "-0" (maintainer request). `ChainRow` "The tuner's big note
  fits every note name..., and the cents with their unit fit after it" (b1e71f4).
