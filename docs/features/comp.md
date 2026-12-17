---
id: comp
name: Comp
status: shipped
since: 2026-10-23
last-verified: 2026-10-23
---

# Comp

## What it does

A pedal-style bass compressor in front of the amp, the way many players put a compressor first on their board.
Turn **Amount** to how much you want your loudest note squashed, pick a **Style** (Smooth, Punch or Clean) and
blend it in with **Mix**. It's off in a fresh instance, so the first thing you hear is your bass as it is.
(Low Glue, the second compressor on the split's clean band, arrives with the split amp and is still building.)

## Why it's built this way

- **Off by default.** Peter, 2026-10-22: Comp off in Init, "as proposed is fine". A fresh instance is your
  instrument, untouched; factory rigs switch it on.
- **Before the amp.** Peter's own board: "i have empress first in the chain". Compressing before the capture
  means Amount sets how evenly the capture is driven.
- **Amount means dB on your loudest note**, the "8 dB on your loudest" recipe, automated: the threshold follows
  from Amount, Ratio and Knee. The loudest note comes from the selected bass profile ([calibration](calibration.md));
  uncalibrated, it is assumed at -12 dBFS.
- **Style picks the detector law; the advanced controls stay yours.** A host can automate Style without
  overwriting a hand-set attack or ratio. The **Style defaults** button writes the style's ratio, knee, attack and
  release into the advanced controls when you want its starting point.
- **Low Guard** (a sidechain high-pass, default 80 Hz) stops low B from pumping the compressor.

## How it works

- Simple: **Comp** on/off (default off) · **Amount** 0-20 dB (default 6) · **Style** Smooth / Punch / Clean
  (Opto / FET / VCA; default Smooth) · **Mix** 0-100 % (default 100) · **Low Guard** on/off (default on) and its
  frequency 20-400 Hz (default 80).
- Advanced: **Ratio** 1:1-20:1, with the top of the range (21) meaning infinity · **Knee** 0-18 dB · **Attack**
  0.1-100 ms · **Release** 30 ms-2 s · **Auto Release** · **Auto Gain** (default on: switching Comp on keeps the
  level at a typical playing level) · **SC Listen** (hear what the detector hears) · **Output** ±12 dB.
- Defaults are the Smooth style: ratio 3:1, knee 12 dB, attack 10 ms, auto release.
- The GR meter shows the largest gain reduction since the last screen refresh, and reads 0 while Comp is off or
  under Safe DI (the detector keeps running then, so engaging Comp never grabs).
- **Safe DI** bypasses Comp along with the capture.
- The tuner and the gate listen before Comp, so compression never changes tuning or gating.
- Not yet: Threshold as its own control (Amount sets it), Post position (1.x), presets in the UI.

## Proof

- "Chain order: the tuner and the gate detector see the signal before Comp": Comp at 20 dB with -12 dB output takes
  a -21.1 dB RMS tone to -42.3 dB, while the gate stays open and the tuner reads the uncompressed level. Moving
  the taps after Comp fails it (tuner read -42.4 dB; mutation check).
- "Fresh instance defaults match spec 6 (Comp off, limiter on, Sub HPF 24 Hz, flat EQ, gate off)".
- "Comp GR meter reads 0 while Comp is off or under Safe DI, and shows reduction when it compresses": 17.6 dB
  with Comp on, 0 dB off and under Safe DI. Forwarding the detector's reduction regardless shows 17.6 dB in all
  three (mutation check).
- "Automation fuzz: every parameter changed every block, no allocation, no NaN, no guard trip" (48 and 44.1 kHz,
  A2 model loaded): 0 allocations, 0 NaN trips.
- "Chunk invariance end to end": irregular host blocks match steady ones to -136.9 dB with Comp, gate and EQ on;
  resetting Comp every block makes it fail (-13.7 dB; mutation check).
- DSP behaviour of the compressor itself: the "Compressor engine, Comp and Low Glue" tests.

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."

## Changelog

- 2026-10-23 — Comp wired into the plugin before the amp, with simple and advanced controls (`9d5ef1a`).
- 2026-10-30 — Amount follows the selected bass profile's loudest note per Style (calibration wiring, 94c74fc).
