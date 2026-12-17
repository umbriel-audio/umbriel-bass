---
id: split-amp
name: Split amp
status: building
since: 2026-10-29
last-verified: 2026-12-15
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

**Auto phase-match.** A capture shifts the phase of the amp band, so the two bands can partly cancel around the
split (a hollow, thin spot right where the low B meets the amp). When a capture loads, Umbriel Bass measures a background
copy of it and lines the bands up: it may flip the amp band's polarity, rotate the phase of one band and delay the
clean band by up to 2 ms. The capture plays from the moment it loads; the correction fades in when it's ready (well
under a second in a normal build). Dragging Split stays instant and click-free. The **Phase chip** tells you how it
went: **Measuring…**, **Locked ✓** (the bands add within 1.5 dB around the split), **OK** (a small dip, 1.5-3 dB),
**Check ⚠** (a capture whose phase changes with how hard you play, or a measurement that failed) or **Manual**. Click
the chip to re-align. In the Split advanced drawer, **Polarity**, **Rotate** and **Fine delay** can each be taken
over by hand: while Auto, the Rotate and Fine delay knobs show the value Auto chose, and grabbing one, or switching
its Auto toggle off (by hand or by automation), starts from that value, so nothing jumps.

**The display.** The hero display shows your low end as a scrolling sonar picture, with the Split as a line you can
drag: the open strings' fundamentals left of the line stay clean, and the ticks under the picture (B E A D G) show
where they fall. Drag the **Clean** and **Amp** handles up or down to set each band's level (the bottom is -inf). A
small curve along the bottom shows how well the bands add at every Split, as the phase fit predicts it, with a readout
for the current Split ("sum within 0.1 dB", "notch 2.4 dB"). **Solo Clean**, **Solo Amp** and **X-ray** (only the
crossover region, where the bands meet) let you hear one part at a time: click to listen until you click again, or
hold to listen only while held. Listening is never saved, and closing the editor turns it off.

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
- **Phase-match without latency.** The fit runs on a background copy of the capture (and the cab, when it sits on
  the amp band), never on the one you hear, at the calibrated playing level, for 10 Split values from 50 to 1000 Hz on
  both slopes plus Blend mode. Dragging Split interpolates between those fits, so it never waits for a measurement.
  The only delay is on the clean band, so the reported latency never changes. It measures again in the background
  when the cab in the amp band changes, when Drive, Grunt or Attack move more than 3 dB, or when the calibration
  changes. A session reopens with the correction it was saved with, exactly, without measuring, but only when the
  same capture (and the same cab, if it sat on the amp band) loads and Drive, Grunt, Attack, the cab placement and the
  calibration are where the fit was made; a different file at the path, a missing cab, a setting moved past the
  re-measure threshold or a fit still running when the session was saved measures again instead.

## How it works

- **Split** 50-1000 Hz (default 150 Hz) · **Slope** LR2 / LR4 (default LR4) · **Overlap** -1 to +1 octave (default 0;
  + spreads the two filters apart so the bands overlap, - leaves a gap).
- **Clean level**, **Amp level**: -36 to +12 dB, and -inf at the bottom of the range.
- **Low Glue** 0-100 % (default 30 %; 0 % bypasses it).
- **Drive** -24 to +24 dB into the capture, compensated by the same amount after it.
- **Grunt** (low shelf, 250 Hz) and **Attack** (high shelf, 2.5 kHz), -6 to +9 dB, before the capture.
- **Cab placement**: High band (default) or Whole rig. With no capture the cab is on the whole (DI) signal as before.
- **Fizz**: Auto (default) is a 5.5 kHz low-pass on the amp band when no cab is in the path, and off when an enabled
  cab is loaded. Turn Auto off to set the cutoff yourself (2-20 kHz); 20 kHz means off. Auto follows the cab as you
  hear it: its amount is exactly 1 minus the cab's weight in each sample, so it fades with the cab's own 30 ms bypass
  or load fade, and a bypass that waits for a cab swap's fade to end keeps the fizz out until the cab actually fades.
- Safe DI and True DI return to the DI (see [Output limiter and safety](output-limiter.md)).
- **Mode**: Split / Blend / Amp / DI (default DI; the first capture load switches to Split once). With no capture
  loaded (or in Safe DI) every mode plays as DI, and the chosen mode is kept for when a capture loads.
- **Blend** 0-100 % (default 50 %). Split: below 50 % the amp band is cut by up to 12 dB, above 50 % the clean band.
  Blend mode: 0 % is the clean path only, 100 % the capture only, linear in between.
- **Clean LPF** (Off, 60-1000 Hz; the top of the range is Off) and **Amp HPF** (Off, 30-500 Hz; the bottom is Off),
  12 dB/oct, act in Blend mode only.
- **Level lock** On (default) / Off. Off plays every mode at unity gain.
- **Phase** (Split advanced drawer): **Polarity** Auto / Normal / Inverted; **Rotate** 0-360° (how far the amp band
  lags the clean band at Split) with **Rotate auto**; a 2nd-order allpass the fit chose keeps its Q and only moves its
  corner; otherwise a 1st-order allpass on one band covers the first half-turn and the same allpass with that band
  inverted the second, so a sweep or automation through 180° or 0° never changes band (no dropout); **Fine delay** 0-2 ms on the clean band with **Delay auto**. All
  default to Auto. **Phase chip** on the Split module: Measuring / Locked / OK / Check / Manual; a click re-aligns
  (every control back to Auto, measured again).
- **Hero display** (N19): the sonar (25 Hz-2 kHz, log axis) of the signal before Comp. **Split line**: drag (Shift
  for fine), double-click for 150 Hz, arrows a semitone (Shift 1 Hz), Page Up/Down half an octave, Home/End 50 /
  1000 Hz; a drag is one host gesture (one automation move, one undo step). The Split knob and the line are the same
  parameter. **Clean / Amp handles**: the plot's top is +12 dB, its bottom -inf; arrows 0.5 dB (Shift 0.1), Page 6 dB,
  Home -inf, End +12 dB, double-click 0 dB. **Open-string ticks** at B0 30.9, E1 41.2, A1 55, D2 73.4 and G2 98 Hz.
  **Sum health**: the fit's predicted notch at the current Split, interpolated in log Split between its grid fits for
  the current slope (Blend mode reads the Blend fit), coloured like the Phase chip; "not measured" with no capture or
  when the fit failed (a fallback isn't a prediction), "measuring…", "manual phase" (the prediction doesn't describe
  manual settings), "no band sum" in Amp and DI. The curve covers the Splits the fit's grid spans, in Split mode.
  **Listen**: Solo Clean / Solo Amp / X-ray, one at a time; a click latches, a second click (or another button) ends
  it, holding longer than 0.4 s listens only while held; keys and screen readers toggle. With no capture, in DI mode
  or Safe DI (only the DI is heard), Solo Clean plays the DI, the clean sound, and Solo Amp is silent (ruled by the
  maintainer, 2026-10-30).

## Proof

Category "HeroDisplay" (`UmbrielBassTests HeroDisplay`), on the real processor's parameters:

- "Dragging the Split line maps pixels to Hz on the log axis and writes splitFreq as one gesture": halfway between
  the 100 and 400 Hz pixels reads 200.0 Hz (a linear axis would read 250); the drag ends on the 400 Hz pixel, stops at
  1000 Hz past the end, records one gesture, and the Split knob follows; a parameter change moves the line.
  Mutation-checked: a linear pixel-to-Hz map fails ("halfway between the 100 and 400 Hz pixels: 962.0 Hz"); a gesture
  per drag event fails ("one gesture for the whole drag -- Expected value: 1, Actual value: 5").
- "Double-click resets Split to 150 Hz; the keyboard steps it, one gesture per key" (balanced, never nested), in
  JUCE's event order (down, up, down, up, then mouseDoubleClick): the second press resets, a wobble during it keeps
  150 Hz, two gestures in all. Mutation-checked: resetting only in mouseDoubleClick fails ("the second press resets
  to 150 Hz -- Actual value: 600", "a wobble keeps 150 Hz -- Actual value: 700", 3 gestures).
- "Band handles write Clean / Amp level by vertical drag, one gesture each, -inf at the bottom": 30 px up from 0 dB is
  the expected dB within 0.15; the bottom reads "-inf". Mutation-checked: without the -inf text, "shown as -inf --
  Actual value: -37.0 dB".
- "Open-string ticks sit at B0 30.9, E1 41.2, A1 55, D2 73.4, G2 98 Hz, and the tuner lights its string": each within
  1 px of width x log(f / 25) / log(80), all left of the default line.
- "Sum health interpolates splitNotchDb in log Split per slope, with honest states": a synthetic table (LR4 1 dB at
  100 Hz, 3 dB at 150 Hz, LR2 10 dB everywhere, one missing fit) reads 2.0 dB at the log midpoint, 1.981 dB at
  122 Hz ("notch 2.0 dB"), the LR2 fits for LR2, "sum within 0.1 dB" under 0.1 dB, and the states above; the curve
  dips deeper at 150 than at 100 Hz and is absent where the fit predicts nothing. Mutation-checked: interpolating in
  Hz instead of log Split fails ("at 122 Hz, LR4 -- Expected value within 1e-06 of: 1.98085, Actual value: 1.88").
- "Listen buttons: a click latches until a second click, a hold listens while held; off when closed".
  Mutation-checked: without the second-press release, "and turns it off on release" fails; without the off on close,
  "closing the display turns Listen off (it's momentary)" fails.
- The sonar, timer and accessibility checks are in the [editor](editor.md)'s proof.

Category "Split" in the test suite:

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

Category "AutoAlign" in the test suite (auto phase-match on the real processor):

- "A known phase problem notches deeply uncorrected and stays within 1.5 dB after the fit (grid, between grid points,
  both slopes)": a test capture inverted, 6 samples late and through a 2nd-order allpass at 3 kHz notches 9.1-25.1 dB
  within Split ±1 octave uncorrected; after the fit the worst notch is 0.01 dB at Splits 90, 150, 250, 400 Hz and two
  points between grid values (175.7, 330.7 Hz), LR2 and LR4, measured through the whole plugin.
- "Dragging Split 50 -> 1000 Hz, a slope change and polarity flips don't click": with a capture that needs a
  2nd-order allpass at every Split, the largest second difference of the output is 0.00113 against the input's
  0.00108 (bound 6x).
- "The capture plays from its load block on (never a silent block); the fit crossfades in; the chip says Measuring,
  then Locked": 345-371 blocks played while the fit ran, quietest block -28 dBFS (bound -34 dBFS).
- "A fit that fails (a broken shadow, a timeout) plays the fallback, says Check, and never mutes"; a capture with no
  file to measure plays uncorrected and says Check.
- "Manual: touching a Phase control seeds it from the auto value (no jump) and it sticks; Re-align returns all three
  to Auto and measures again".
- "Session: reopening restores the stored fit bit-identically without probing; a session without one measures on
  load" (no probe on reopen; bit-identical audio after a re-prepare; the stored form round-trips exactly).
- "Re-fit triggers: Drive > 3 dB and a cab on the high band re-fit after the debounce; smaller or quick changes don't
  (once)" (300 ms debounce; Drive +2 dB nothing, +4 dB one re-fit, three quick moves one re-fit; Grunt, cab load, cab
  off).
- "Automation fuzz of the Phase controls, Split, slope and mode: no allocation, no NaN; chunk invariance" (bit-identical
  across host block patterns with a restored fit). "The correction never changes the reported latency (44.1, 48,
  96 kHz)": 30 / 0 / 79 samples with no capture, with the fit and with a 2 ms manual delay.
- "Real captures (A2, wavenet) at Split 150 Hz: no notch deeper than 3 dB after the fit" (plain Release builds):
  `A2.nam` 0.05 dB (LR4) and 0.06 dB (LR2) after the fit, 3.81 / 4.99 dB uncorrected, Locked; `wavenet.nam` 0.00 dB
  (0.24 / 0.20 dB uncorrected), Locked.
- Mutation checks, each failing its test: the correction not applied (aligned notches 9.1-25.1 dB, `A2.nam` 3.81 /
  4.99 dB, no crossfade seen), no crossfade on a structure change (a click: 0.0902 at the polarity flip), the fade
  dropping the outgoing chain (quietest block -40.0 dBFS, click 0.0203), the stored fit ignored on reopen (a probe
  ran), seeding skipped (delay 0 instead of 0.26 ms), Re-align not measuring, the debounce removed (requests while
  the inputs move), a fit's status forced to Locked (a failed fit said Locked), an allocation in the per-block
  correction (1500 heap operations), the correction depending on the host block size (not bit-identical), the latency
  reported +96 samples with a capture. Found and fixed on the way: the 2nd-order allpass's Q jumped when the slope
  changed between two fits (a click, 0.0168 against 0.00108); Q is now smoothed per sample like its corner.
- "The allpass part of the correction: captures that need a 2nd-order or a 1st-order allpass notch deeply
  uncorrected and stay within 1.5 dB after the fit (both slopes)": a capture needing a 2nd-order allpass (fit: AP2 on
  the clean band, ~200 Hz) at Splits 300, 400, 600 Hz notches 6.5-33.5 dB uncorrected and 0.01 dB at worst aligned;
  one needing a 1st-order allpass (fit: AP1 on the clean band, ~154 Hz) at 250, 400, 600 Hz notches 10.4-41.1 dB
  uncorrected and 0.00 dB aligned. Each case requires the fitted correction to contain an allpass.
- "Phase rotate: seeding round-trips every fitted allpass exactly; each manual family is continuous over the whole
  turn (no dropout crossing 180 or 0 degrees); the amp band lags by the set angle": 72 fitted allpasses (1st and 2nd
  order, both bands, three corners, Q 0.5 / 0.9 / 2, at 60 / 150 / 400 Hz) come back exactly; each family reads back
  the angle set within 0.27°; sweeping 170 -> 190° and 350 -> 10° through the correction blocks, the lowest 512-sample
  block of either band is -0.03 dB; through the processor, the amp band alone while Rotate crosses 180° stays at
  -0.00 dB (bound -1.5 dB); Rotate 90° and 270° shift the amp band by -90.39° and +89.61° at Split.
- "Turning Rotate or Delay Manual by its Auto toggle (message thread) or by automation (another thread) seeds it from
  the auto value: no jump, and the value set afterwards plays": touching Rotate and Fine delay on captures fitted with
  an AP2 and an AP1 keeps order, band, corner (within 0.005 octave), Q and delay at Splits 100, 150, 300 Hz; an Auto
  toggle writes the auto values into the parameters at once; automation from another thread plays the auto value
  until the timer writes it in; a session saved with Manual values reopens with them (Rotate 123°, delay 0.7 ms).
- "Seeds snap like the parameters: once Rotate and Fine delay hold the seed, they are never written again (no stream
  of gesture-less host edits)": seeds 229.395° / 0.382 ms (off the 0.01° step); after touch, Auto back on and
  automated Auto off, 60 timer ticks (2 s) send 0 host notifications, both latches release, and a message-thread Auto
  toggle sends none either. Mutation-checked (engine release on the unsnapped seed; the processor's equal-value guard).
- "A Rotate or Fine delay value set together with its Auto flag turning off ... plays as set and stays": automation
  in one block (Rotate 90°, delay 0.25 ms) and value-then-Auto on the message thread (120°, 0.7 ms) keep the
  parameter and play it after 10 timer ticks. Mutation-checked on both paths.
- "UI: clicking the Rotate or Fine delay knob without moving (a real juce::Slider gesture) keeps the auto correction;
  while Auto the knobs show the auto values": a click through juce::Slider's own mouse handling leaves the parameter
  at the auto value (229.4°, 0.382 ms) and the correction unchanged.
- "Session: a stored fit is used only for the capture and high-band cab it was fitted on and the settings it was
  fitted at; anything else (a changed file, a missing cab, Drive moved, a fit in progress) measures": the same files
  reopen without a probe (bit-identical table, with a cab on the high band too); a different file at the path, a
  missing cab and Drive +6 dB since the fit each measure once; a session saved while a fit runs stores none.
- "A fit that fails…" also covers a probe that measures but whose grid runs out of time: it plays the measured
  polarity + delay (inverted, 0.145 ms) and the chip says "Alignment failed (timed out): playing with polarity + delay
  fallback"; a probe that fails says "playing without phase correction".
- Review-fix mutation checks, each failing its test: the allpass applied to the wrong band (aligned notches 2.4-19.0 dB
  on the allpass captures, Rotate 90° measured +90.4°), the 2nd-order rotation solved with the wrong root (round trips
  to 23.5 kHz), the old Phase rotate that changed band at 180° (the amp band down 18.7 dB in the processor, 15.6 dB
  in the blocks), the corner jump at 0/360° glided instead of crossfaded (-1.77 dB), the fallback without its polarity
  ("norm"), the measured flag ignoring a grid timeout, the Auto-toggle seeding off (Rotate left at 0), the engine's
  automation seed off (delay 0 instead of 0.382 ms), the knob's pre-grab hook off (the click doesn't seed), the
  restore not resetting the engine's Manual seeding (a restored Rotate replaced), the restore ignoring the capture's
  hash (no probe on a changed file), ignoring the fitted settings (no probe at Drive +6 dB) and storing a fit in
  progress.

## Known limits

- **The sum-health curve is the fit's prediction** at the Splits it measured (interpolated between them), not a live
  measurement and not a frequency response. Overlap isn't in it (the fit doesn't model Overlap), and Blend shows only
  a readout. The Overlap zone, the per-band energy meters and comp sliver, the Blend-mode layer drawing and
  double-click-to-type are not built yet.
- **Listen row.** Solo Clean, Solo Amp and X-ray (the sum band-passed ±1 octave
  around Split) are momentary: never saved, Off on reopen, 20 ms crossfades. Where only the DI is heard (no capture,
  DI mode, Safe DI) the DI counts as the clean sound: Solo Clean plays it and Solo Amp is silent (ruled by the
  maintainer, 2026-10-30). The buttons are in the hero display. Proof: the "Listen" tests in
  `Tests/WiringTests.cpp`. Solo Clean with no capture, in DI mode and in Safe DI is within 0.01 dB of the DI at 50 Hz
  and 1 kHz (bound 0.1 dB) and Solo Amp is silent (exact zeros); with a capture in Split mode Solo Clean has no 1 kHz
  (−66 dB). Mutation-checked: muting the DI in Solo Clean again fails ("Solo Clean plays the DI", −240 dB). X-ray follows Split: at Split 600 Hz it passes 600 Hz (−0.1 dB) and takes 75 Hz and
  4.8 kHz out (−48.2 / −51.2 dB). This was mutation-checked: an X-ray fixed at 150 Hz fails. X-ray output is
  bit-identical however the host chunks blocks.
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
- **Auto phase-match** measures at -12 dBFS (the uncalibrated playing level) until per-bass calibration is wired in.
  It doesn't re-measure on Overlap, Blend or band-level changes (Split and Overlap only interpolate). A reopened
  session that plays its stored fit isn't re-verified in the background yet (the plan: say "Check" if a fresh measurement would differ). A fit takes
  well under a second in a normal build; one that runs past 5 s falls back to polarity + delay and says Check. A capture
  with no file behind it (only in tests) plays uncorrected. While a new capture loads, it plays uncorrected for the
  moment its fit takes, so a strongly misaligned capture can sound thin around Split until the correction fades in.
- **A Rotate or Fine delay value set in an earlier block than its Auto toggle turning off** (or, on the message
  thread, before the audio thread processed it) counts as the old value: switching to Manual seeds the auto value over
  it. A value that changes in the same block as the toggle plays as set. Typing a value into the Rotate or Fine delay text box while
  Auto doesn't switch it to Manual; grabbing the knob or using its arrow keys does.

## Compatibility notes

- Sessions saved before Mode existed reopen in the mode they played in: Split if they refer to a capture (even one
  that is now missing), DI if not. Sessions saved before the split itself still reopen as a split (not Amp mode);
  nothing has been released publicly, so that stays as it is.
- The DI path (no capture, DI mode, Safe DI) now carries the crossover allpass's phase (magnitude unchanged): a DI
  recorded before and after this change won't null against each other, but sounds the same. True DI is unchanged.

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."
Not separately confirmed, still open: Solo Clean / Solo Amp / X-ray by ear once the processor's listen modes are wired (does X-ray make a notch
easy to hear?). Split 150 Hz, Low Glue 30 % and the Fizz Auto corner by ear at the v0.3 alpha; mode switching with Level
lock on (is each mode the same loudness by ear?), the Blend law in both modes, and Clean LPF / Amp HPF. Auto phase-match
(the v0.3 alpha by-ear check): Split 150 Hz with real captures, aligned against Polarity-only (Manual), on 5
captures; the correction fading in after a load.

## Changelog

- 2026-10-29 — Split topology in the engine (crossover, Low Glue, matched clean-band delay, Grunt/Attack, Drive,
  cab placement, Fizz, band levels) and its parameters (a8b7ad3).
- 2026-10-29 — Review fixes: the clean band follows a High-band cab's own delay; no NaN left in the split while
  Safe DI or True DI hides it; shipped-path swap, latency, matched-delay-fade and True DI timing tests; the DI <->
  split dip at Split measured and recorded as a known limit (a8b7ad3).
- 2026-10-30 — Modes (Split / Blend / Amp / DI) on the always-running split path with 40 ms crossfades, Blend
  law, Clean LPF / Amp HPF, Level lock, DI -> Split on the first capture, pre-Mode session migration; the DI <-> split
  dip at Split fixed by phase-matching the DI to the crossover (fa58159).
- 2026-10-30 — Review fixes: LR2 feeds the capture its inverted high band, so no mode change dips at LR2; Level lock
  keeps the gains in play through capture loads and Quality switches and renders the cab; the Slope-change dip
  bounded and documented; the True DI test compares against the raw chain again (fa58159).
- 2026-10-30 — Auto phase-match: background fit on capture load (10 Splits x both slopes + Blend) at the calibrated
  level, interpolated while Split moves and crossfaded between structures in the split path; re-fit on cab, Drive /
  Grunt / Attack > 3 dB and calibration changes; stored in the session and restored verbatim; Phase chip; manual
  Polarity, Rotate and Fine delay; the 2nd-order allpass's Q smoothed (94c74fc).
- 2026-10-30 — Auto phase-match review fixes: Phase rotate never changes band at 180° (no dropout); a session's
  stored fit is tied to the capture's and high-band cab's SHA-256 and the settings it was fitted at; switching to
  Manual seeds from the auto value from the knob, the Auto toggles and automation; a grid timeout plays the polarity +
  delay fallback and says so; tests for the allpass part of the correction (94c74fc).
- 2026-10-30 — Manual seed latch fixes: seeds snap to the Rotate / Fine delay step, so a parameter that already holds
  the seed is never re-written (no stream of gesture-less host edits); a Rotate or Fine delay value automated in the
  same block as its Auto flag turning off (or set just before Auto on the message thread) plays as set instead of
  being overwritten by the seed (94c74fc).
- 2026-10-30 — Hero display: draggable Split line (one gesture per drag), Clean / Amp level handles, open-string
  ticks, sum-health readout and curve from the fit, Solo Clean / Solo Amp / X-ray buttons wired to the engine's listen
  modes, sonar fed by the engine's pre-comp tap (1464fb4).
- 2026-10-30 — Listen row: with no capture, in DI mode or Safe DI, Solo Clean plays the DI (the clean sound) instead
  of silence; Solo Amp stays silent there (maintainer ruling) (1464fb4).
- 2026-11-05 — Fizz Auto follows the cab as heard (1 - the cab's per-sample weight, its own 30 ms fade law) instead of
  the requested bypass, so a bypass deferred behind a cab swap's fade no longer brings the fizz in early ("Spectrum"
  tests: first difference at the heard switch, max step within the steady states across bypass, un-bypass, clear and
  load; mutation-checked) (858ae1b).
- 2026-12-15 — The chain row shows which band plays in each mode: both lanes in Split and Blend; in Amp the clean
  lane, its caption and its knobs dim; in DI mode, under Safe DI or True DI, or with no capture playing, the amp lane
  dims and the lower lane reads "DI" with Low Glue and Clean dimmed (the DI skips them, as `engine::ModeMix` plays
  it). Dimmed knobs still work. `ChainRow` "The Amp + Cab lanes follow what plays..." (fcaea05).
