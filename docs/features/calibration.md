---
id: calibration
name: Calibration and bass profiles
status: shipped
since: 2026-10-30
last-verified: 2026-12-15
---

# Calibration and bass profiles

## What it does

Press **Calibrate** (in the Input module, or "Calibrate new bass..." in the header's Bass profile picker), say whether
the bass has passive or active pickups, play your loudest note for about two seconds, and optionally play normally for
ten. Umbriel Bass saves the result as a profile for that bass ("My bass", "Alembic", "Squier P") and selects it. From then
on Comp Amount means "this many dB off your loudest note", Low Glue works on your low end, and Drive's 0 dB point is
the same on every bass. Switch basses by picking another profile in the header.

## Why it's built this way

A passive bass and a hot active bass can be 12 dB or more apart at the input. Without calibration the same Comp
setting squashes one and ignores the other, and a rig sounds different on each bass. Peter's rulings: calibration is a
short wizard (under a minute) stored **per bass, never inside rigs**, and per-bass profiles are in 1.0 ("yes"). The gain
order is calibration gain -> Comp -> Drive, so Drive never changes how hard Comp works and rigs mean the same on every
bass. Uncalibrated, Umbriel Bass assumes a loudest note of -12 dBFS and shows a gentle "Calibrate" hint; nothing else
changes.

## How it works

- **The wizard**: a 3 s count-in, then about 2 s of "play your loudest note" with a level meter and a countdown, then
  a check off the audio and message threads. Too quiet, too hot (the input clipped) and no signal end with a plain
  reason and **Try again**. Then "play normally" for 10 s (or **Skip**: the typical level is then 6 dB under the loudest
  note), a name (default "My bass"), **Save**. About 20 s end to end.
- **What it measures**, at the engine input after Input trim and before the calibration gain: the loudest note's peak
  (the calibration gain brings it to -12 dBFS), the loudest note through each Comp Style's detector (LN), the loudest
  note through Low Glue's detector after the Split low-pass (LN-low), and the typical playing level.
- **Bass profile picker** (header): every profile, "No profile (uncalibrated)", "Calibrate new bass...", and Rename /
  Delete for the active one. The "Calibrate" hint shows next to it while uncalibrated.
- **Profiles are per computer**: they live in the user's app-data folder (`Umbriel Audio/Umbriel Bass/profiles`), are
  shared by every instance (an instance follows a selection made in another within about a second), and are never
  written into sessions or rigs. Opening a session never changes the selected profile.
- **Split moves**: when Split sits more than 1/3 octave away from where LN-low was measured, LN-low is measured again
  from the stored loudest-note snippet, in the background, a quarter of a second after Split stops moving.
- Switching profiles mid-performance ramps the gain (20 ms) and glides the compressor thresholds: no click.
- Input trim counts as part of the bass: change it after calibrating and the levels move with it.
- The [first-run setup](first-run.md) runs these same steps after an input-trim step, on a computer's first open.

## Proof

Tests (`UmbrielBassTests CalibrationWiring`), with two synthetic basses 12 dB apart, each calibrated through the real
recorder at the engine input and the real analyser (the headless Calibrate flow):

- "Calibrated: Comp Amount gives the same reduction on each bass's loudest note (two basses 12 dB apart)": at Amount
  6 dB, Smooth 6.07 / 6.07 dB, Punch 5.19 / 5.19 dB, Clean 5.93 / 5.93 dB (passive / active); uncalibrated the same
  setting gives 0.00 vs 2.28 dB. Not applying the profile's LN to Comp fails it (0.71 dB on Smooth), and so does not
  applying the calibration gain (1.40 vs 8.73 dB).
- "Calibrated: Drive's 0 dB point (the level into the capture) matches across the two basses": -10.84 vs -10.84 dBFS
  into the capture (uncalibrated -18.84 vs -6.84). The Sub HPF before the capture reshapes the waveform, so the peak
  sits a little above the -12 dBFS the calibration aims at.
- "Calibrated: Low Glue runs at the profile's LN-low (same reduction on both basses)": 10.12 vs 10.12 dB at 100 %
  (uncalibrated passive: 0.11 dB). Without LN-low wired to Low Glue: 5.07 dB, which fails.
- "Uncalibrated: bit-identical to the engine with the pre-calibration inputs (unity gain, built-in levels)", also while
  recording and with a profile that was never calibrated. A calibration gain of 1.0001 when uncalibrated fails it.
- "Switching profiles mid-stream is click-free and allocation-free on the audio thread": 0 allocations; largest second
  difference 1.1e-4 while switching every 0.25 s vs 2.1e-5 steady (limit 10x). Snapping the gain instead of ramping
  it gives 0.147 and fails.
- "LN-low is re-measured from the snippet when Split moves more than 1/3 octave (debounced), not on a small move":
  -18.12 dB at 150 Hz -> -17.32 dB at 300 Hz; 165 Hz and 320 Hz moves keep it. Re-measuring on every move fails it.
- "Recorder: fed after Input trim and before the calibration gain, allocation-free, overflow counted": the take equals
  the input to 1e-6 under a +8 dB calibration gain; 63232 samples dropped and counted when nobody drains. Recording
  after the calibration gain fails it (and makes the second bass read "too hot").
- "Calibrate flow, headless: idle -> recording -> analysing -> take -> result -> saved and selected" and "Calibrate flow:
  too quiet, too hot and no signal end in readable errors, and retry records again"
- "Profiles never appear in the session: getStateInformation carries nothing of them"
- "Calibrate dialog: the header's picker and the Input button open it; its buttons follow the flow"

The analysis itself is covered by the "Calibration" category (LN per Style and LN-low against analytic detector
readings, the recorder) and the profile store by "BassProfiles".

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."
Not separately confirmed, still open: Comp Amount should feel the same on Peter's Alembic as on a passive bass after calibrating each.

## Changelog

- 2026-12-15 `fcaea05` — the chain row's Calibrate key always reads "Calibrate" (it added a "!" while uncalibrated;
  maintainer request). It is still lit in the accent colour until the selected bass is calibrated.
- 2026-10-30 `94c74fc` — wired in: profile -> calibration gain, Comp LN per Style, Low Glue LN-low; Calibrate dialog;
  header profile picker; Calibrate hint.
- 2026-10-23 `9d5ef1a` — analysis, recorder and profile store built and tested, not yet wired into the plugin.
