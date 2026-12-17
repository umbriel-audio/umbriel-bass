---
id: latency-and-sample-rates
name: Latency and sample rates
status: shipped
since: 2026-10-22 (6bf8ca6)
last-verified: 2026-10-23
---

# Latency and sample rates

## What it does

Umbriel Bass tells your DAW exactly how much delay it adds, so your bass lines up with the drums. That delay stays the
same whatever capture or IR you load. It works at any common sample rate, and high session rates don't add harsh
high-frequency artefacts.

## Why it's built this way

- **Latency is measured, not counted.** The early build added up the resampler's parts and under-reported by 2-5
  samples at every resampled rate. Now the resampler measures its own delay when it starts, and that's what the
  DAW gets.
- **A fixed 48 kHz engine.** NAM captures are trained at a fixed rate, usually 48 kHz. Running the whole chain at
  48 kHz behind one converter pair means the reported latency depends only on the session rate, so it never
  changes when you swap a capture. The trade-off is deliberate: at a 44.1 kHz session the engine always pays about
  0.7 ms (30 samples) for the conversion, even with nothing loaded. Constant latency is worth more than that
  saving.
- **An anti-alias filter on the way back down.** At 88.2 kHz and above, converting down to 48 kHz could fold
  ultrasonic content into the audible band. A filter before the conversion removes it.

## How it works

- No controls. At a 48 kHz session there is no conversion and no added latency.
- At other rates the engine converts in and out once; the delay is fixed when the DAW starts playback.
- The one exception: a capture trained at a rate other than 48 kHz converts again inside its slot. Its extra delay
  is reported too, and goes away when the capture is unloaded.
- IRs at any sample rate run at the engine rate and never change latency.

## Proof

- "Reported latency equals measured delay at every host rate and block size": 44.1, 48, 88.2, 96 and 192 kHz,
  blocks of 1, 17, 64, 511 and 4096 samples; reported within ±1 sample of measured, at most 0.16 samples off after
  rounding (commit 6bf8ca6). Mutation-checked.
- "Reported latency holds with irregular host blocks"; "Delay metric sees a model's own delay (guards against a
  vacuous latency pass)"; "Resampler never underruns or prints for block sizes 1-4096".
- "Latency is known at prepareToPlay and doesn't change when a 48 kHz model or any IR loads".
- "Boundary downsampling doesn't alias": a 30 kHz tone at 88.2/96/192 kHz sessions is at least 82 dB down
  (commit 4591b74; the test fails above -40 dB); 40 Hz-18 kHz flat within ±0.5 dB.
- "Resamples at 44.1 kHz, reports latency and keeps level".

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."
Not separately confirmed, still open: high-rate anti-aliasing

## Changelog

- 2026-10-22 `6bf8ca6` — reported latency is the measured resampler delay (was 2-5 samples short).
- 2026-10-23 `4591b74` — fixed 48 kHz engine with constant latency; anti-alias filter at high host rates.
