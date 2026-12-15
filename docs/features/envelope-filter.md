---
id: envelope-filter
name: Envelope filter
status: building
since: 2026-10-30
last-verified: 2026-11-05
---

# Envelope filter

## What it does

An envelope filter for bass: pick a Sound (Funk, Growl, Tuba or Subtle), then play. The harder you dig in, the further
the filter opens: Funk gives the quack, Growl the synthy growl. Sweep, Cutoff, Resonance and Mix adjust it. It's
wired into the plugin: the Env filter chip on the chain row (before the split; its lamp shows it on, a click on the
lamp turns it on or off) opens the Env filter page (On, Sound keys, Sweep, Cutoff, Resonance, Mix, the live response
and cutoff graphs, the rest under MORE), off in a fresh instance and in old sessions.

## Why it's built this way

Peter: "the point would be to be able to get that funky tone, synthy growl, etc." He finds his hardware envelope
filter "too complex for a board", so the face is one choice and three knobs. It's not a clone of his pedal: "we
don't need to copy [it] exactly, we just need something to do that role for the sound."

- **Sweep is relative to your loudest note.** Your calibrated loudest note opens the filter exactly Sweep octaves, so
  Funk and Growl behave the same on an active or a passive bass without retuning.
- **Funk is band-pass plus dry.** The band-pass peak is in phase with the dry signal, so blending in dry bass adds
  low end without cancelling the quack.
- **Lows stay full, and there's no self-oscillation**, both per Peter's rulings. Bass keep restores the low-pass
  passband that resonance would otherwise thin. Resonance stays below the oscillation point, and its ring is short
  even at the lowest cutoff.
- **Zero added latency.** No oversampling. The aliasing test sets how far Saturation goes.

## How it works

- **Where it sits:** after the Comp and before the split, full range, so both bands hear it and the capture's grit
  follows the envelope. Its moving phase is common to both bands, so the stored phase alignment stays valid. The
  detector listens to your playing before the Comp (Advanced: after the Comp), so Comp settings don't change the
  sweep. Level lock and the alignment probe leave it out: it's common to every mode and it moves, like the Comp.
- **Parameters** (version hint 6, appended; old sessions load with them at their defaults, so they sound the same):
  `envOn` (off), `envSound` (Funk / Growl / Tuba / Subtle), `envSweep` 0–5 oct, `envCutoff` 30 Hz–12 kHz,
  `envResonance` 0–8 (the 1.0 cap; there's no self-oscillate option), `envMix` 0–100 %. Advanced: `envVoice`,
  `envPoles`, `envResponse` (Smooth / Fast / Manual), `envAttack`, `envRelease`, `envDirection`, `envSensitivity`,
  `envCurve`, `envDetector` (your playing / after comp), `envDetectorHpf` (off, 20–400 Hz; 60 Hz by default),
  `envSaturation`, `envBassKeep`, `envOutput`.
- **Detector low cut default: 60 Hz** (it was off until 2026-11-05). With it off, the same pluck on low B opens the
  filter less than on G (spread across B0..G2: Funk 0.50, Growl 0.58 octaves, against 16 §7's 0.5); 60 Hz is the lowest
  setting that keeps both within it (0.17), so every string sweeps alike. Picking a Sound doesn't set it. Sessions and
  rigs saved by the plugin keep the value they were saved with (off, in anything saved before the change); a
  hand-written rig without the key gets 60 Hz. The Funk Filter and Growl Filter starter rigs set 60 Hz explicitly.
- **Picking a Sound** in the editor loads its voicing, slope, envelope, Cutoff, Sweep, Resonance, Mix and Saturation
  into those parameters at once, each as its own edit, as if you'd set each knob. It works like Comp Style's defaults
  button: only a player's pick does it. Host automation of `envSound` and reopening a session change the label only
  and keep the knobs as they are. So a bounce never depends on when a background timer runs, and automation never
  writes eight other lanes. To change the sound from automation, automate the knobs.
- **Calibration in the plugin:** when the profile is applied, the active bass profile's loudest-note snippet, at the
  level the detector hears it (after the calibration gain), is replayed through the filter's detector once with the
  Detector low cut off and once per point of a 14-point grid across its range (20–400 Hz, interpolated between). So a
  low cut still lets the loudest note open the full Sweep. With Comp on, the engine adds Comp's gain on the loudest
  note to the Saturation reference every block, because the filter hears the comp output. That gain is −Amount plus
  auto-gain makeup, through Mix and Output, on Comp's static curve. With the After-comp detector, it also adds that
  gain to the detector reference. A calibrated profile without a snippet uses its calibrated peak for every entry,
  because the low cut's effect can't be known without the note.
- **Controls (block settings):** Sound; Sweep 0–5 oct; Cutoff 30 Hz–12 kHz; Resonance 0–10 (8–10 stays at the 1.0
  cap); Mix 0–100 %. Advanced: Voicing (low-pass / band-pass), Slope (4-pole Deep / 2-pole Bright), Envelope
  (Smooth / Fast / manual attack 0.3–50 ms and release 20 ms–2 s), Direction (up / down), Sensitivity −24…+12 dB,
  Curve (Classic / Even), detector low cut (off, 20–400 Hz; the block's own default is off, the plugin's 60 Hz),
  Saturation 0–100 %, Bass keep 0–100 %, Output ±12 dB.
- **Sounds (starting values, to be tuned by ear):**

  | Sound | Voicing | Envelope | Cutoff | Sweep | Resonance | Saturation | Mix |
  |---|---|---|---|---|---|---|---|
  | Funk | band-pass | Fast | 300 Hz | 3 oct | 7 | 10 % | 60 % |
  | Growl | low-pass, 4-pole | Smooth | 110 Hz | 3.5 oct | 7 | 60 % | 100 % |
  | Tuba | low-pass, 4-pole | Smooth | 80 Hz | 2.5 oct | 1 | 70 % | 100 % |
  | Subtle | low-pass, 2-pole | Fast | 400 Hz | 2 oct | 2 | 0 % | 70 % |

- **Detector:** a separate input (it'll listen to your playing before the Comp). A 40 ms peak hold, so low B and drop
  A don't wobble the cutoff. Fast is 0.7 ms attack / 60 ms release; Smooth is 6 ms / 180 ms plus a 15 ms smoother.
- **Filter:** a zero-delay-feedback 4-pole ladder. The voicings are taps of the same loop. Saturation drives a
  bounded saturator ahead of the ladder, relative to your loudest note. A second one inside the loop has a fixed
  drive that grows with Resonance, which keeps the resonant peak bounded. Inside the loop, Saturation would have had
  about 1 dB of range at Resonance 7 (the peak bound sets its bottom, the aliasing test its top).
- **Control grid:** the envelope-to-cutoff mapping, knob smoothing and coefficients update every 4 samples (exact at
  each grid point, linear between), so the output is the same however the host chunks its blocks. It was 16 samples:
  at Fast, Sweep 5 and k = 3.9 the ramps across a 16-sample step left a −52 dB residual against a per-sample-exact
  control, short of 16 §7's −60 dB.
- **Smoothing:** knobs glide over about 20 ms. On/off and voicing changes crossfade over 20 ms, and the filter keeps
  running while off, so switching on never grabs.
- **Calibration:** "play your loudest note" is replayed through the detector (once per envelope speed). Until then,
  the loudest note is taken as −12 dBFS.
- **Threading:** settings and calibration are set on the audio thread from the owner's parameter snapshot. The cutoff
  and envelope meters are atomics an editor can poll.
- **Still to come:**
  - The sonar cutoff marker (the hero display); an "edited" mark on Sound after a knob moves.
  - Auto level, and its test (16 §7: toggle × each Sound on a synthetic phrase, ±1 dB; automation never changes the
    stored makeup).
  - Per-stage tanh in the ladder (only the loop input saturates for now).
  - A detector shared with the Comp.
  - String evenness on a real CC0 DI (the test models the strings: no DI ships with the tests). The 60 Hz default
    rests on the modelled strings; the spread isn't monotonic in the low cut (40 Hz 0.51 / 0.61, 60 Hz 0.17, 80 Hz
    0.32 / 0.38, 100 Hz 0.33 / 0.38, 150 Hz 0.16 / 0.17), so it's worth confirming by ear on two basses.

## Proof

All in `Tests/EnvelopeFilterTests.cpp` (category `EnvelopeFilter`), at 48 kHz:

- *Fixed-cutoff response matches the analytic bilinear ladder*: LP4/LP2/BP2 × 5 cutoffs × k 0–3.9, worst 0.066 dB
  (bound 0.1 dB). LP4 at k = 0 is −12.04 dB at the cutoff. The BP2 peak sits at the cutoff (k = 0), or where the
  analytic ladder puts it (6 % lower at k = 3).
- *Low end preserved*: 41 Hz gain 0 ± 0.2 dB with bass keep at any resonance, and −20·log10(1+k) ± 0.2 dB without it.
  Funk keeps 41 Hz within 1 dB of its dry share at any cutoff.
- *Funk dry phase*: band-pass + 60 % Mix never dips more than 1 dB below the dry level (deepest −0.49 dB).
- *Envelope timing*: 63 % / 90 % points within 10 % (Fast attack 0.71 ms, release 60.0 ms; Smooth 21.98 / 195.6 ms,
  matching the analytic cascade), on DC steps and on 41.2 Hz / 1 kHz bursts.
- *Low-B ripple*: 0.000 oct peak-to-peak on sustained 30.9 and 27.5 Hz (bounds 0.1 oct Smooth, 0.3 oct Fast).
- *Sweep is relative to LN*: the same pluck at −24 and −12 dBFS, each calibrated, gives identical cutoff
  trajectories (bound 0.05 oct). The loudest note opens Sweep ± 0.1 oct.
- *No self-oscillation*: every Sound at Resonance 10, Saturation 0/100 %, 4 cutoffs, sweep and plucks at LN + 6 dB.
  Peak +11.7 dB re LN (bound +12; Subtle, Saturation 100 %, cutoff 300 Hz, sweep), and −125 dBFS 2 s into silence
  (bound −90).
- *Aliasing at zero added latency*: 1–4 kHz sines at LN, Saturation 100 %, k = 3.5 and 3.95 (Resonance 10).
  Non-harmonic content is at most −57.3 dB at k = 3.5 and −52.8 dB at k = 3.95 (bound −50). There's no latency: the
  dry path reaches the output on the same sample.
- *Saturation works across its range*: Funk and Growl as shipped, a steady A2 with six harmonics at LN. The power at
  the harmonics the shaper makes (7 and up) rises about 3 dB per 25 % step: Funk −45.4 → −33.2 dB, Growl −26.6 →
  −15.7 dB (bounds: ≥ 2 dB per step, ≥ 10 dB over the range).
- *Saturation is LN-relative*: a 55 Hz sine at LN through LP4/LP2, k 0–3.95, Saturation 0/50/100 %, comes out at
  its own peak within 0.006 dB (bound 0.03 dB). The same pluck at −24 and −12 dBFS, each calibrated, gives the same
  output waveform up to the level ratio (residual −139 dB, bound −90). With audioDb left uncalibrated, the residual is
  −7.6 dB.
- *Parameter smoothing*, *chunk invariance* (blocks of 1/17/64/4096 bit-identical through Sound, On and automation
  changes), *zero allocations*, *non-finite recovery* (reset within one grid step, then sample-identical to a
  clean run), *denormal tail* (exact zero).
- *CPU*: 0.39 % of one core per instance (81 ns/sample on the 4-sample grid, 57 on the old 16-sample one; Release, dev
  machine). Target 0.6 %; the gate is 1 % in plain Release. `UmbrielBassBench` prints each Sound's figure
  too (0.34–0.38 % at block 64 on a busy dev machine; A2-Full 2.66 % in the same run).

In `Tests/EnvFilterDeferredTests.cpp` (the deferred 16 §7 tests), at 48 kHz:

- *No clicks* (`EnvelopeFilter`): the filter against a per-sample-exact reference (the same ladder and mapping with the
  control evaluated every sample on the grid's own timeline; the test checks that alignment: one sample either way is
  −36 dB). Fast, Sweep 5, k = 3.9 on a five-string DI phrase: −77.6 dB band-pass, −83.1 dB 4-pole low-pass; Cutoff
  automation 30 Hz ↔ 12 kHz in 10 ms: −88.2 dB; Sound changes every 0.3 s and On/off every 0.7 s: −102.9 dB (bound
  −60 dB overall; worst 5 ms window −59.1 dB, bound −50). No NaN. Mutation-checked: the old 16-sample grid fails
  (−52.0 dB) and so does a filter without knob smoothing (−3.2 dB on the automation).
- *String evenness* (`EnvelopeFilter`): open B0, E1, A1, D2, G2 modelled as the same relative pluck (a fifth of the
  string, pickup at 12 %, velocity), each at the same K-weighted loudness, calibrated on the loudest. Peak cutoff spread:
  Funk 0.50 oct and Growl 0.58 oct with the low cut off; 0.17 oct at 60 Hz (0.16–0.38 at 80–150 Hz, 0.51–0.61 at
  40 Hz; not monotonic). The bound (0.5 oct) is checked at the registry's default low cut (60 Hz, the lowest setting
  that meets it for both), read from `ParamIds.h`. Off is pinned: under 0.6 oct (today 0.504 / 0.577), so it can't get
  less even unnoticed. Mutation-checked: a detector that ignores its low cut fails at 60 Hz (0.50, 0.58 oct), a
  square-law detector with the low cut off fails the off pin (0.92, 1.06 oct) while 60 Hz still passes, and the default
  moved back to off fails the bound at the default.
- *Split common-mode* (`Wiring`): identity capture, Split mode at 80, 150, 300 and 600 Hz, a fixed band-pass (250 Hz,
  Resonance 4) and a 4-pole low-pass (400 Hz, Resonance 6): output with the filter on over off equals the block's own
  response at ten tones from 45 Hz to 2.5 kHz, worst 0.000 dB (bound 0.2). Mutation-checked: the filter on the amp
  band only misses by up to 16 dB below the split.
- *Shipped VST3* (`Shipped`): the built `Umbriel Bass.vst3` restores a DI session with the filter on (band-pass,
  Sweep 4, Cutoff 180 Hz, Resonance 6, Mix 80 %, Saturation 40 %) and plays it sample-identically to the in-process
  processor (bound −80 dB). Mutation-checked: a hosted session with the filter off fails (difference +12 dB re the
  output's level).
- Auto level isn't built yet; its test (toggle × each Sound, ±1 dB) waits with it.

In the plugin, `Tests/WiringTests.cpp` (category `Wiring`), at 48 kHz:

- *Off is bit-identical*: Off with every other setting far from its default matches an instance at the defaults
  sample for sample, on DI and with a capture (mutation-checked: a filter that ignores Off differs in all 96000).
- *Before the split*: a fixed 30 Hz low-pass takes a 70 Hz tone in the clean band down 32.2 dB and a 1 kHz tone in the
  amp band down 121.7 dB (Split mode, identity capture). Both bands losing level would also fit a filter after the
  sum, so Translate, which is tapped after the split and scales exactly with its note, tells the two apart. With the
  low-pass on, a 55 Hz note drops −25.4 dB and its Translate 3rd harmonic drops −24.1 dB (bound: within 2 dB). The
  test was mutation-checked: with the filter moved after the sum, the harmonic drops −0.0 dB.
- *Detector at the pre-comp tap*: Comp off vs on (20 dB, Limit) gives identical cutoff trajectories (bound 1e−6 oct);
  with the detector moved after the Comp they differ by 1.78 oct (mutation-checked).
- *Sweep relative to LN in the engine*: two basses 12 dB apart, each with its own calibration, sweep within 0.05 oct
  of each other (the loud one peaks at 3.22 oct); the quiet one against the loud calibration differs by > 0.5 oct.
- *Calibration reaches the engine*: a profile created in the test (one 55 Hz pluck, +4 dB calibration gain) is
  selected. All 31 calibration entries in the engine's parameters match the snippet × gain measured directly, within
  1e−3 dB. The engine runs the Off entry (−16.72 dB), and with the low cut at 150 Hz the 150 Hz entry (−23.47 dB).
  With Comp on at 8 dB, the Saturation reference moves by Comp's gain at LN (−4.00 dB) and the pre-comp detector
  reference stays put. With the After-comp detector, the detector reference moves too. A profile without a snippet
  uses its calibrated peak everywhere. Mutation-checked three ways, each failing: dropping the hand-over to the engine
  (the engine runs −12 dB), ignoring the low cut, and dropping Comp's gain. The engine's formula for Comp's gain at
  LN is checked independently against the real Compressor (a steady 1 kHz note scaled so its detector reads LN, gain
  measured once settled): this profile −4.00 dB, Punch / Limit / Mix 60 % / +3 dB −0.89 dB, Clean / 4:1 / hard knee /
  Auto gain off −7.00 dB, formula and Compressor within 0.01 dB (bound 0.1 dB). Mutation-checked: leaving out Auto
  gain's makeup in the formula fails (−8 vs −4.00 dB; −2.18 vs −0.89 dB).
- *Sound macro*: picking Growl in the editor's Sound box loads Cutoff 110 Hz, low-pass, Deep, Mix 100 %. Automating
  `envSound` (no gesture) changes the label only: Cutoff and Resonance keep their values. A restored session keeps its
  own edits, and `applyEnvelopeSound` loads Subtle. Mutation-checked: a macro run on every value change fails
  ("automation: Cutoff unchanged", 300 instead of 500).
- Automation fuzz (0 allocations, no NaN), chunk invariance, unchanged latency at 44.1/48/96 kHz, old sessions at
  the defaults: as listed under [Translate](translate.md).

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."
Not separately confirmed, still open: Peter's gate: Funk and Growl must do the job on two basses (active and passive) without touching a knob.

## Changelog

- 2026-11-05 — Detector low cut default off → 60 Hz (Peter's ruling on the string-evenness result): registry default
  and its snapshot, the Funk Filter and Growl Filter starter rigs set 60 Hz, and the string-evenness test checks the
  0.5 oct bound at the registry default. Old sessions and rigs keep their saved value. A tone change for new
  instances: low strings now open the filter as far as high ones (3e21c5c).
- 2026-11-05 — The deferred 16 §7 tests: no clicks vs a per-sample-exact reference, string evenness (bound at 60 Hz;
  off, the shipped default, pinned as a known gap; the low cut's default is a question for Peter), Split common-mode, shipped VST3 with the filter on; a bench entry. The no-clicks test found the 16-sample control grid
  short of −60 dB at Fast / Sweep 5 / k = 3.9, so the grid is now 4 samples (CPU 0.27 → 0.39 %). For Peter's ear: at
  Fast attacks the cutoff now follows the envelope 0.25 ms sooner and without 3 kHz-rate ramp steps; expected
  inaudible (3e21c5c).
- 2026-11-05 — N3 Env filter page: Sound keys draw each Sound's own shape from its defaults (Funk band-pass, Growl deep
  low-pass: the mockup's swap fixed), a live MORE summary, response and cutoff-over-time graphs (95e747c).
- 2026-11-05 — The page's RESPONSE graph and Sound-key curves draw this filter's own small-signal ladder (feedback k
  with the ring cap, the voicing taps, Bass keep, makeup), tested against the DSP's measured response (95e747c).
- 2026-10-30 — Wired into the plugin after the Comp and before the split, detector at the pre-comp tap, Sweep from
  the bass profile's loudest note; parameters, Sound macro, main-panel module and Advanced drawer (e46c3b2).
- 2026-10-30 — Review fixes: the Sound macro runs only on a player's pick, never on automation. Calibration is kept
  per Detector low cut and follows Comp's gain at LN. Processor-level calibration test added; the placement test now
  tells pre-split from post-sum (e46c3b2).
- 2026-10-30 — The calibration test checks Comp's gain at LN against the real Compressor, not only the engine's own
  formula (e46c3b2).
- 2026-10-30 — Envelope filter DSP block, Sounds and tests; not wired into the plugin yet (076ba0b).
- 2026-10-30 — Review fixes: Saturation moved to a pre-shaper so it works across its range at Resonance 7. Makeup now
  accounts for the loop's feedback. Saturation range, LN-relative makeup and audioDb tests added; aliasing also
  checked at Resonance 10. Threading contract written down; atomic meters (076ba0b).
