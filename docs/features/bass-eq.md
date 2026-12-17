---
id: bass-eq
name: Bass EQ
status: shipped
since: 2026-10-23
last-verified: 2026-11-05
---

# Bass EQ

## What it does

A four-band, preamp-style EQ after the amp and cab: Bass, Low-mid, High-mid and Treble. It starts flat, so it
changes nothing until you turn a knob.

## Why it's built this way

- **After the amp and cab**, like the EQ on a bass amp's preamp or a DI box: it shapes the finished sound
  rather than what goes into the capture.
- **Flat is exactly flat.** At 0 dB every band is the identity, so a fresh instance passes your signal untouched.
- **Smoothed per sample**, so sweeping a frequency while playing never zippers or clicks.

## How it works

- **EQ** on/off (default on; it's flat anyway). Switching off ramps out over 20 ms.
- **Bass** shelf ±15 dB at 40 / 80 / 100 Hz (default 80).
- **Low-mid** ±15 dB, 150 Hz-1 kHz (default 400 Hz), Q 0.5-4 (default 0.7).
- **High-mid** ±15 dB, 500 Hz-4 kHz (default 1.5 kHz), Q 0.5-4 (default 0.7).
- **Treble** shelf ±15 dB at 4 kHz.
- The EQ page's curve editor shows the EQ's exact response and, faintly behind it, a live spectrum of the EQ's
  **output** (after the sum, cab and gate; before Translate, the limiter and the output gain), so what you see under a
  boost is the boost's result. 4096-point Hann FFT, 1/6-octave smoothing, its own dBFS scale (-96 to 0), at most 30
  fps and only while the page shows. The engine feeds it through a second lock-free tap next to the sonar's (>= 250 ms;
  overflow is dropped and counted; the audio is bit-identical with or without a reader). When the page shows again it
  throws away what waited in the tap (old audio: a full tap keeps the oldest) and starts from the floor, so it draws
  only live audio; at silence (the engine still pushes every block) it stops analysing and repainting.

## Proof

- "Fresh instance defaults match spec 6 (Comp off, limiter on, Sub HPF 24 Hz, flat EQ, gate off)".
- "S1: fresh instance, no model: non-silent, undistorted, within 1 dB of the input loudness": -20.68 dBFS in,
  -20.82 dBFS out; a -12 dBFS low E's 2nd and 3rd harmonics at -111.8 and -125.7 dB.
- "Chunk invariance end to end" (EQ boosted and cut) and "No parameter changes the latency (reported, and the
  measured onset at 48 kHz)": every EQ control at both ends of its range leaves the latency and the impulse onset
  unchanged.
- DSP behaviour of the EQ itself: the "Bass EQ" tests.

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."

## Changelog

- 2026-10-23 — Bass EQ wired into the plugin after the cab, with its controls in the editor (`9d5ef1a`).
- 2026-11-05 — EQ page: a faint live spectrum of the EQ's output behind the curve, fed by a second engine analysis
  tap ("Spectrum" tests: tap == the EQ's output sample for sample, engine-rate order at 44.1 kHz, overflow counted,
  allocation-free, bit-identical audio with or without a reader across host chunkings, latency unchanged, a sine's
  peak at its frequency, frames allocation-free, <= 30 fps, only while showing; shown again or opened after a note,
  no frame draws the old audio; a silent engine leaves it idle, no analysis or repaint; each mutation-checked)
  (858ae1b).
