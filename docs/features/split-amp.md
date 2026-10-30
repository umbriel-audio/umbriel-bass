---
id: split-amp
name: Split amp
status: building
since: 2026-10-29
last-verified: 2026-10-30
---

# Split amp

## What it does

Load a capture and your bass splits in two at 150 Hz: the low end stays clean (gently levelled by Low Glue) and
only the upper band goes through the amp capture. Your low B stays tight and solid however hard you drive the amp.
With no capture loaded you hear your clean DI (its level and frequency balance as before; its phase now follows the
crossover, see Compatibility notes). The advanced controls set where the split sits, how steep it is, how hard the
capture is driven (Drive changes the grit, not the volume), the amp band's low and high voicing (Grunt, Attack),
whether the cab sits on the amp band or the whole rig, the fizz filter and the level of each band.

**Modes** pick how the clean and amp sides combine: **Split** (the two bands above), **Blend** (both full range, a
SansAmp-style dry/wet mix, with an optional Clean LPF and Amp HPF), **Amp** (the capture alone, full range, as it was
captured) and **DI** (your clean DI; the capture keeps running silently). A fresh instance starts in DI; loading your
first capture switches to Split once, and after that the mode is yours. **Blend** means "more clean or more amp" in
every mode. **Level lock** (on by default) keeps every mode and Blend setting at the same loudness, so switching
changes the tone, not the volume. Switching modes is a 40 ms crossfade with no click and no dropout.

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
- **Modes are a bypass, not a rebuild.** Peter, on Split in 1.0: "If it would have a bypass, then yes, we'd want it."
  Every path (DI, clean, amp with the capture) runs all the time; a mode only changes their weights, so switching
  never cold-starts a filter or the capture.
- **No dip at the crossover.** A Linkwitz-Riley crossover's two bands add up to an allpass (at Split, -1 for LR4), so
  fading the raw DI against the split cancelled a tone at Split for a moment. The DI and the full-range paths now run
  through that same allpass, so every mode change and capture load fades between signals with the same phase.
  The DI keeps its magnitude exactly; only its phase follows the crossover. True DI stays the raw dry signal.
- **LR2 feeds the capture its high band as the crossover makes it (inverted).** LR2's bands only sum flat with the
  high band inverted, and LR2's allpass is inverted above Split too, so the capture sees the signal above Split
  inverted at LR2 in every mode (Split's band and Blend / Amp's full range alike) and nothing is flipped after it.
  Mode changes at LR2 then fade between signals of the same polarity. (Flipping after the capture instead made the
  amp band fade through silence on every Split <-> Blend / Amp change at LR2.) A capture with strongly asymmetric
  clipping hears an inverted high band at LR2; LR4, the default, inverts nothing. Ruled by the maintainer (2026-10-30): keep this, since a dropout on every mode change is worse; an LR2 check on an asymmetric capture is part of the v0.3 listening pass.
- **Blend law.** In Split it only cuts (up to 12 dB off one band), so it can never clip; in Blend it is a linear
  mix, because the aligned lows of the two paths are correlated (an equal-power law would bump them by 3 dB at 50 %).
- **Level lock** measures each mode with a built-in synthetic bass phrase (E1 to G2) when a capture loads, on a
  background copy of the capture, never on the one you hear, and again (debounced) when Drive, Grunt, Attack, Split,
  the band levels, Low Glue, Fizz, Clean LPF / Amp HPF, Normalize, the input gain or the cab change. The cab is
  included at its placement (on the DI and amp band, or on the whole rig), as its impulse response. The reference is
  Split at Blend 50 %, so the default sound is never changed by it. While a new capture's (or the other Quality
  size's) gains render, the gains already playing stay, so the level moves once, ramped, never down to unity and back.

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
- **Mode**: Split / Blend / Amp / DI (default DI; the first capture load switches to Split once). With no capture
  loaded (or in Safe DI) every mode plays as DI, and the chosen mode is kept for when a capture loads.
- **Blend** 0-100 % (default 50 %). Split: below 50 % the amp band is cut by up to 12 dB, above 50 % the clean band.
  Blend mode: 0 % is the clean path only, 100 % the capture only, linear in between.
- **Clean LPF** (Off, 60-1000 Hz; the top of the range is Off) and **Amp HPF** (Off, 30-500 Hz; the bottom is Off),
  12 dB/oct, act in Blend mode only.
- **Level lock** On (default) / Off. Off plays every mode at unity gain.
- Not yet: phase auto-fit and the polarity, phase-rotate and fine-delay controls come with the alignment work.

## Proof

Category "Split" in the test suite:

- "Bands sum flat: identity capture, LR4 and LR2, Split 60-1000 Hz, hosts 44.1/48/96 kHz (20 Hz-20 kHz)": worst
  deviation 0.049 dB from the DI path across 24 combinations (bound 0.1 dB; the crossovers alone sum to 0.005 dB,
  the rest is the amp band's 5 Hz DC block at 20 Hz). Un-inverting the LR2 high band fails it by 21-27 dB.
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

Category "Modes" in the test suite (modes and Level lock):

- "Routing: Split bands, clean muted in Amp, amp muted in DI, full range in Blend": with a silent capture Amp mode is
  below -80 dB and Blend 50 % plays the clean path full range at -6.02 dB (60 Hz and 2 kHz); with a +6 dB capture DI
  stays at 0 dB and Amp / Blend 100 % play +6.02 dB at 60 Hz and 2 kHz.
- "Clean LPF and Amp HPF act only in Blend mode": Clean LPF 150 Hz takes 2 kHz to about -45 dB in Blend and leaves the
  DI untouched; Amp HPF 300 Hz takes 60 Hz to about -28 dB in Blend and does nothing in Split or Amp mode.
- "No capture: every mode plays as DI, and the stored mode is kept" (identical output to 1e-6).
- "Blend law": Split at Blend 0 / 25 / 50 / 75 / 100 % gives 2 kHz -12.00 / -6.00 / 0.00 dB and 40 Hz -6.10 / -12.01 dB
  at the other end, never above 0 dB; Blend mode gives (1 - Blend) of the clean path (-3.10 dB at 30 %) and an
  identity capture sums to 0 dB at every setting.
- "Level lock: every mode and Blend setting within 1 dB of Split 50 %": on the reference phrase played live, worst
  0.03 dB (identity capture) and 0.10 dB (a hot saturating capture whose modes spread over 15 dB without Level lock:
  DI -9.3 dB, Amp +5.7 dB); a different bass line (B0 to F2, square-like) stays within 0.77 dB and 1.63 dB (bound
  2 dB). "Level lock off is unity" (identical to 1e-6).
- "Level lock recomputes on a Drive change: debounced, off the audio thread, crossfaded": nothing renders on the
  first tick after a change; after the 150 ms debounce the background render runs while the audio thread keeps
  processing (49 blocks of 64 during it, no allocation); the Amp gain moves -5.68 -> -4.24 dB and the 1 kHz envelope
  never steps (largest step 0.00005 against 0.057 of total change).
- "Level lock keeps the gains in play while a capture load or a Quality switch renders (no unity step)": in DI mode
  with the hot capture (DI makeup +9.25 dB) a capture load keeps +9.25 dB until the new gains land, and an `A2.nam`
  Quality Full -> Lite switch keeps +12.67 dB, then moves to Lite's +12.53 dB; the output stays within 0.005 dB
  throughout (bound 1 dB). The Quality switch resizes the background copy instead of reloading the file.
- "Level lock renders the cab at its placement": with a bass-cut test cab (300 Hz high-pass, -3 dB) every mode is
  within 0.11 dB (High band) and 0.10 dB (Whole rig) of Split 50 %; the same rig with the cab left out of Level lock
  is 5.28 / 4.01 dB off. Loading the cab after the capture recomputes (DI makeup 9.25 -> 14.49 dB).
- "DI -> Split on the first capture only; afterwards the mode sticks"; "Sessions: the mode restores verbatim; a session
  saved with no capture switches at its first load"; "Sessions from before Mode" (see Compatibility).
- "Mode crossfades (40 ms): no dip at Split beyond 3 dB, no click, no silent block (identity capture, LR4)": all 12
  mode pairs at 150 Hz, deepest -1.24 dB, highest +1.21 dB mid-fade; no step above 1.2x the tone's own, no quiet
  64-sample block. "Capture load and clear": -0.01 dB at Split (it was -35 dB). "A mode change takes 40 ms": 10-90 % in
  32.00 ms.
- "Mode crossfades inside the amp band (2 kHz) and at LR2 (150 Hz and 2 kHz): no dip beyond 3 dB": all 12 mode pairs,
  deepest -1.16 dB and highest +1.02 dB in each of LR2 150 Hz, LR2 2 kHz and LR4 2 kHz (DI -> Amp starts from the
  band shapes DI kept from Split).
- "Known limit, bound: a Slope change flips the polarity above Split, so it dips there for at most 10 ms": on the DI
  path and in Split, both directions, 2 kHz falls to about -31 dB mid-fade and stays below -6 dB for 10.0-10.1 ms
  (bound 11 ms); at Split (150 Hz) -3.41 to -3.47 dB (bound -4 dB); 50 Hz -0.37 dB at worst (bound 0.5 dB); the level
  afterwards within 0.1 dB.
- "Automation fuzz: mode, Blend, Level lock, Clean LPF, Amp HPF every block" with Drive changes and background
  renders, 44.1 / 48 / 96 kHz: no allocation, no NaN. "Chunk invariance in Blend mode with Clean LPF, Amp HPF and
  Level lock gains" (-120 dB bound). "Latency: unchanged by mode, Blend and Level lock": measured = reported in every
  mode (e.g. 33 vs 33.03 with a 44.1 kHz capture at 48 kHz; 60 vs 60.21 at 44.1 kHz; 145 vs 145.10 at 96 kHz).
- Split category, adapted: "DI <-> split crossfade at the Split frequency: no dip beyond 3 dB" (the old known-limit
  test, now bounding the dip); "No capture: Split and Slope set only the DI's phase": DI magnitude within 0.1 dB across
  Split 50 / 150 / 1000 Hz and both slopes, every other split setting still bit-identical.
- Mutation checks, each failing its test: the DI and full-range paths without the crossover allpass (mode changes dip
  -37 to -63 dB at Split, DI -> Blend / Amp -4.0 dB), Level lock gains ignored (modes 5.4 dB apart with an identity
  capture, 9.5 dB with the hot one), no DI -> Split on the first capture (mode stays DI), no pre-Mode session migration
  (a session with a capture reopens in DI). Found and fixed on the way: the mode mix was set mid-block, so ramps
  started at a chunk-dependent sample (chunk invariance failed at -12 dB).
- Review fixes, each mutation-checked: the LR2 inversion moved back after the capture (Split <-> Amp at LR2 -51.0 dB
  at 2 kHz and -11.8 dB at 150 Hz, Split <-> Blend -9.0 dB, DI -> Amp -7.8 dB; a Slope change in Split -9.3 / -9.6 dB
  at Split); a 40 ms slope fade (2 kHz below -6 dB for 20.0 ms); the gains reset to unity on a load or Quality
  switch (DI right after the change at 0 dB instead of +9.25 / +12.67 dB, output off by 9.25 / 12.67 dB); the cab
  left out of the render (modes 5.28 dB apart on High band, 4.01 dB on Whole rig); True DI through a first-order
  allpass (0.571 off the raw reference in the Split test "True DI = trim, Sub HPF, DC block and limiter only…",
  which again compares against the raw chain through the full-range test seam with an empty slot).

## Known limits

- **A Slope change dips everything above about twice Split for about 10 ms.** LR2's sum is inverted above Split and
  LR4's isn't, so the 20 ms crossfade between them passes through a null there (2 kHz at Split 150 Hz: about -31 dB
  mid-fade, below -6 dB for 10 ms; -3.5 dB at Split; nothing below Split). It happens on the DI path too (with no
  capture, the DI follows the crossover's phase), which didn't react to Slope before Modes. No click; it is the
  price of crossfading two crossovers rather than switching one.
- **Overlap other than 0** makes the two bands no longer sum to the allpass the DI follows, so a mode change can
  bump or dip by up to the Overlap's own ripple.
- **Split <-> Blend bumps up to +1.2 dB mid-fade** (the band shapes and weights fade together).
- **Level lock ignores Comp**, and renders the cab as its impulse response (exact for an IR; a cab *model* is treated
  as linear). It is exact on the reference phrase; other material can differ by about 1-2 dB (see Proof). A capture
  with no file behind it (only in tests) plays at unity; a cab with no file behind it is left out.
- **Loading a different capture moves the level once** when its gains land (a render later, ramped over 40 ms): until
  then the previous capture's gains play.

## Compatibility notes

- Sessions saved before Mode existed reopen in the mode they played in: Split if they refer to a capture (even one
  that is now missing), DI if not. Sessions saved before the split itself still reopen as a split (not Amp mode);
  nothing has been released publicly, so that stays as it is.
- The DI path (no capture, DI mode, Safe DI) now carries the crossover allpass's phase (magnitude unchanged): a DI
  recorded before and after this change won't null against each other, but sounds the same. True DI is unchanged.

## Listening sign-off

pending: Split 150 Hz, Low Glue 30 % and the Fizz Auto corner by ear at the v0.3 alpha; mode switching with Level
lock on (is each mode the same loudness by ear?), the Blend law in both modes, and Clean LPF / Amp HPF.

## Changelog

- 2026-10-29 — Split topology in the engine (crossover, Low Glue, matched clean-band delay, Grunt/Attack, Drive,
  cab placement, Fizz, band levels) and its parameters (96601fb).
- 2026-10-29 — Review fixes: the clean band follows a High-band cab's own delay; no NaN left in the split while
  Safe DI or True DI hides it; shipped-path swap, latency, matched-delay-fade and True DI timing tests; the DI <->
  split dip at Split measured and recorded as a known limit (96601fb).
- 2026-10-30 — Modes (Split / Blend / Amp / DI) on the always-running split path with 40 ms crossfades, Blend
  law, Clean LPF / Amp HPF, Level lock, DI -> Split on the first capture, pre-Mode session migration; the DI <-> split
  dip at Split fixed by phase-matching the DI to the crossover (uncommitted).
- 2026-10-30 — Review fixes: LR2 feeds the capture its inverted high band, so no mode change dips at LR2; Level lock
  keeps the gains in play through capture loads and Quality switches and renders the cab; the Slope-change dip
  bounded and documented; the True DI test compares against the raw chain again (uncommitted).
