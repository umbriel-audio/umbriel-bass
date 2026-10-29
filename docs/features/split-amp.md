---
id: split-amp
name: Split amp
status: building
since: 2026-10-29 (uncommitted)
last-verified: 2026-10-29
---

# Split amp

## What it does

Load a capture and your bass splits in two at 150 Hz: the low end stays clean (gently levelled by Low Glue) and
only the upper band goes through the amp capture. Your low B stays tight and solid however hard you drive the amp.
With no capture loaded you hear your clean DI, exactly as before. The advanced controls set where the split sits,
how steep it is, how hard the capture is driven (Drive changes the grit, not the volume), the amp band's low and
high voicing (Grunt, Attack), whether the cab sits on the amp band or the whole rig, the fizz filter and the level
of each band.

## Why it's built this way

- **Split by default once a capture loads.** The capture only sees the band above the split, so it never
  intermodulates on sub notes ("farty" drive). Peter on the default split: "ok yeah, 150 is fine." 150 Hz keeps
  every open-string fundamental (B0 to G2) clean.
- **The bands add back to your exact DI.** Linkwitz-Riley crossovers (LR4 default, LR2 optional) sum flat. A capture
  trained at another sample rate runs its own resampler, which delays the amp band; the clean band is delayed by the
  same measured amount, so the two add without a notch at the crossover, with no added latency. While one capture
  crossfades to another with a different delay, the clean band crossfades between the two delays with the same
  weights. A cab model that resamples itself (on the High band) delays the amp band too, and the clean band follows
  that delay as well.
- **Grunt and Attack sit on the amp band only** (B7K style). Peter, 2026-10-22: "yes".
- **Two compressors, one engine.** Comp sits before the split; Low Glue (30 %) is the one-knob leveller on the clean
  band. Peter: "let's do it."
- **Cab on the high band by default**, so a short or guitar-voiced IR can't touch the sub; "Whole rig" puts it after
  the sum.
- **Nothing clicks.** Every control is smoothed, a slope change crossfades between two always-running crossovers,
  and loading or clearing a capture crossfades between the DI and the split.

## How it works

- **Split** 50-1000 Hz (default 150 Hz) · **Slope** LR2 / LR4 (default LR4) · **Overlap** -1 to +1 octave (default 0;
  + spreads the two filters apart so the bands overlap, - leaves a gap).
- **Clean level**, **Amp level**: -36 to +12 dB, and -inf at the bottom of the range.
- **Low Glue** 0-100 % (default 30 %; 0 % bypasses it).
- **Drive** -24 to +24 dB into the capture, compensated by the same amount after it.
- **Grunt** (low shelf, 250 Hz) and **Attack** (high shelf, 2.5 kHz), -6 to +9 dB, before the capture.
- **Cab placement**: High band (default) or Whole rig. With no capture the cab is on the whole (DI) signal as before.
- **Fizz**: Auto (default) is a 5.5 kHz low-pass on the amp band when no cab is in the path, and off when an enabled
  cab is loaded. Turn Auto off to set the cutoff yourself (2-20 kHz); 20 kHz means off.
- Safe DI and True DI return to the DI (see [Output limiter and safety](output-limiter.md)).
- Not yet: the Mode switch (Split / Blend / Amp / DI) and Blend arrive next; until then a loaded capture always plays
  as a split. Phase auto-fit and the polarity, phase-rotate and fine-delay controls come with the alignment work.

## Proof

Category "Split" in the test suite:

- "Bands sum flat: identity capture, LR4 and LR2, Split 60-1000 Hz, hosts 44.1/48/96 kHz (20 Hz-20 kHz)": worst
  deviation 0.049 dB from the DI path across 24 combinations (bound 0.1 dB; the crossovers alone sum to 0.005 dB,
  the rest is the amp band's 5 Hz DC block at 20 Hz). Removing the LR2 polarity stage fails it by 21-27 dB.
- "A capture with an inner resampler (trained at 44.1 kHz) still sums flat: the clean band is delayed to match":
  worst 0.012 dB with a 33.07-sample capture delay; without the matched delay 0.56 dB (Split 150 Hz) and a 7.3 dB
  notch (Split 1000 Hz).
- The amp band's DC block keeps a capture's own offset out: "S4" with `A2.nam` in the split reads DC -95.6 dBFS
  (-47.7 dBFS without it).
- "Low Glue acts on the clean band only": 100 % vs 0 % takes a hot 60 Hz tone down 7.4 dB and leaves 2 kHz within
  0.001 dB.
- "Grunt (250 Hz low shelf) and Attack (2.5 kHz high shelf) shape the amp band, not the clean band": +4.49 / -3.00 dB
  (Grunt +9 / -6 at 250 Hz) and +4.50 / -3.00 dB (Attack at 2.5 kHz), half the shelf gain at the corner as designed;
  a clean-band 80 Hz tone moves 0.001 dB.
- "Drive: output-compensated (identity capture within 1 dB from -24 to +24 dB) and it changes the grit": level
  within 0.001 dB across the range; on a saturating test capture the 3rd harmonic rises -74 → -50 → -27 dB from
  Drive -12 to +12 dB.
- "Clean and Amp level: gains, and -inf silences a band"; "Cab placement: High band leaves the clean band untouched;
  Whole rig filters both" (a -12 dB test cab moves a 40 Hz tone 0.03 dB on High band, 12.04 dB on Whole rig);
  "Fizz: Auto = 5.5 kHz LPF with no cab in the path, off with one; manual cutoff; 20 kHz = off" (-3.01 dB at 5.5 kHz
  with no cab, 0.000 dB with one).
- "Loading and clearing a capture crossfades DI <-> split: no click, never a silent block"; "Split, Overlap, slope,
  levels and Drive move smoothly: no zipper or click on a sweep".
- "No capture: the split is inaudible, whatever its settings (the DI path is unchanged)": bit-identical output.
- "Automation fuzz: every split parameter changed every block, with capture loads: no allocation, no NaN" (44.1, 48,
  96 kHz; Debug builds also catch malloc); "Chunk invariance end to end with a capture and every split stage engaged"
  (-140 dB); "Latency: unchanged by every split parameter and by capture loads at 44.1/48/96 kHz; measured =
  reported at every block pattern" (blocks 256, 17, 1024 and irregular 1-511; a broadband probe with energy in both
  bands; e.g. 33 reported vs 33.03 measured with a 44.1 kHz capture at a 48 kHz host, 145 vs 145.10 at 96 kHz).
- "Cab on the High band that resamples itself (a 44.1 kHz cab model): the clean band follows its delay, the bands
  sum flat": worst 0.004 dB with a 33.07-sample cab delay (bound 0.1 dB); without the clean band's cab-delay match
  0.56 dB (Split 150 Hz) and 7.34 dB (Split 1000 Hz).
- Shipped-path versions of the slot-swap invariants (EngineTests and LatencyTests run them on the `captureFullRange`
  test seam, which probes the capture alone; these run the split as it ships):
  - "Split path: capture swaps crossfade with no click and no silent block, no allocation (48 and 96 kHz)": the
    largest step during swaps equals the steady step at gain 1 (0.03264 / 0.03264 at 48 kHz; bound 1.05x), quietest
    block 0.0437 RMS against 0.0442 for the gain-0.25 tone.
  - "Split path: swaps from another thread never silence the output": 300 racing loads, quietest 64-sample block
    0.171 RMS (bound 0.05).
  - "Capture swap 48 -> 44.1 -> 48 kHz capture in the split: the clean band's delay follows the 30 ms fade (no
    comb)": the output stays the raised-cosine mix of the two settled rigs within -87.5 / -94.6 dB RMS (worst sample
    -61 dB; bounds -50 dB RMS, -30 dB worst) while the two rigs differ by 3 dB; with the clean band at the new delay
    alone it is -22 dB RMS and a -7 dB jump.
- "NaN while Safe DI hides the split…" and "NaN while True DI hides the processed path…": see
  [Output limiter and safety](output-limiter.md).
- Mutation checks, each failing its test: no Drive compensation (+20.9 dB at Drive +24), the cab always after the
  sum (-12.04 dB on the clean lows), Fizz Auto ignoring the cab (-3.01 dB), True DI ignored (1.24 off), an allocation
  in the split (1216-2590 heap operations caught); the matched delay ignoring the slot's fade (-21.9 dB error, -7.2 dB
  jump), no cab-delay match on the clean bypass (0.56 / 7.34 dB), the slot's first fade block silenced (swap tests:
  click 0.076 vs 0.034, silent block 9e-5 RMS; racing swaps 1.7e-4 RMS), the reported latency +2 samples (every split
  latency case), a 50 ms DI <-> split fade (dip below -6 dB for 25.7 ms).

## Known limits

- **DI <-> split crossfade dips at the Split frequency.** The LR4 sum is an allpass equal to -1 at Split, so halfway
  through the 20 ms DI <-> split crossfade (capture load or clear, Safe DI toggle) a component at Split cancels.
  "DI <-> split crossfade at the Split frequency: the dip (the LR sum is -1 there) stays inside the 20 ms fade"
  measures it on a capture load and clear at 150 Hz: deepest -35.1 dB (load) / -46.5 dB (clear), below -6 dB for
  10.0 ms, below -3 dB for 14.1 ms (theory for the linear fade: 10 ms and 14.2 ms), back to 0.01 dB after the fade.
  Bounds: below -6 dB at most 11 ms, below -3 dB at most 15 ms, nothing below -1 dB outside the fade. It isn't a
  click, but it is a short dropout around Split on every such transition. **N11b must address mode crossfades vs
  crossover phase** (for example, fade the DI through the matching allpass).

## Compatibility notes

- Sessions saved before the split (state schema below v3) that have a capture loaded now reopen as a split at
  150 Hz with Low Glue 30 % and Fizz Auto, instead of the capture full range. Accepted for now: nothing has been
  released publicly, and N11b adds Mode (with which such sessions could reopen in Amp mode).

## Listening sign-off

pending: Split 150 Hz, Low Glue 30 % and the Fizz Auto corner by ear at the v0.3 alpha.

## Changelog

- 2026-10-29 — Split topology in the engine (crossover, Low Glue, matched clean-band delay, Grunt/Attack, Drive,
  cab placement, Fizz, band levels) and its parameters (uncommitted).
- 2026-10-29 — Review fixes: the clean band follows a High-band cab's own delay; no NaN left in the split while
  Safe DI or True DI hides it; shipped-path swap, latency, matched-delay-fade and True DI timing tests; the DI <->
  split dip at Split measured and recorded as a known limit (uncommitted).
