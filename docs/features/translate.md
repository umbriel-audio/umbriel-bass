---
id: translate
name: Translate
status: building
since: 2026-10-30
last-verified: 2026-11-05
---

# Translate

## What it does

Translate makes your low end audible on phones and laptop speakers. It adds harmonics of the notes you play, so your
ear hears the low note even on a speaker that can't play it. One knob, Translate 0–100 %. Advanced: harmonic range and
character. A Phone preview lets you hear what a phone does to your tone, with an "audible on phone" reading. Both
are wired into the plugin: the Translate chip on the chain row (after EQ) shows the amount and opens the Translate
page, which holds Amount, Range and Character, the hold-to-listen Phone preview key and the reading.

**Phone preview is a monitoring aid that is never saved.** A plugin can't tell whether the host is monitoring or
rendering, so while the toggle is on it changes the output, recordings and bounces included. It's never stored in a
session and it's off whenever the plugin opens or a session is restored. Turn it off before you render. The panel says
so under the toggle ("Affects the output while on"), and while the preview is on that line reads "ON: changes the
output and renders" in the warning colour. The plugin editor shows no tooltips, so the warning can't live only there.

## Why it's built this way

The pain it solves: "great solo, gone in the mix". Phones and laptops band-pass around 300 Hz–3.5 kHz, so most bass
fundamentals (41–300 Hz) simply vanish there. A driven capture already adds harmonics, which is why grind translates.
Translate gives clean tones the same reach.

- **Harmonics 2–5 of the clean low band.** It works from the clean band after Low Glue, so the amp never re-distorts
  it. Its harmonics are added after the sum, and it adds harmonics only, never more fundamental.
- **Zero added latency, no oversampling.** It never delays anything and never changes the plugin's reported latency.
- **The same amount on soft and hard playing.** The harmonics follow your playing level 1:1, so Translate 30 % sounds
  like 30 % whether you play softly or dig in. A plain waveshaper adds proportionally more harmonics the harder you
  play.
- **Good defaults for one knob.** Too much sounds fake on full-range systems. The knob has an audio taper (50 % is
  −12 dB, 71 % is −6 dB), so the first half is fine control.

## How it works

- **Where it sits:** Translate taps the clean band after Low Glue (lined up with the amp band, before the phase
  alignment) and adds its harmonics after the sum and the Bass EQ, before the limiter. The clean band always runs, so
  Translate works in every mode, with or without a capture. Level lock leaves it out: it's added equally in every
  mode, so it doesn't change one mode's level against another. Solo Amp mutes it with the clean band.
- **The gate closes Translate too** (ruled by the maintainer, 2026-10-30): the noise gate closes on the summed signal
  so the clean low end never rings on after the gate closes. Translate's harmonics are added after that point, so they
  get the gate's own per-sample gains, lined up with the tap's delay (no added latency). Hum or a ringing string in a
  pause leaves no harmonics behind: a closed gate takes them down by its Range, like everything else. With the gate
  off nothing changes.
- **Parameters** (version hint 6, appended; old sessions load at the defaults): `translateAmount` 0–100 % (default
  0 %: nothing added, bit-identical), `translateRange` (the harmonic range's high corner, 600 Hz–4 kHz, default
  1.5 kHz; the low corner stays at 120 Hz), `translateCharacter` 0–100 % (default 50 %).
- **Phone preview in the plugin:** a runtime toggle (not a parameter) on the output after the output gain, with a
  20 ms crossfade. The simulation always runs on a copy, so "audible on phone" reads (0–100 %, about ten times a
  second) whether the preview is on or not.
- **Controls (block settings):** Amount 0–100 % (gain = Amount², 0 % is exact silence). Character 0–1: 0 even
  harmonics only (octave-up, warm), 0.5 balanced, 1 odd only (hollow). Harmonic range: a band-pass with a low corner of
  60–400 Hz (default 120 Hz) and a high corner of 600 Hz–4 kHz (default 1.5 kHz). Changes glide over about 20 ms.
- **Levels:** at Character 0.5 the harmonics fall 3 dB per step (2nd 0 dB, 3rd −3, 4th −6, 5th −9). At Translate
  100 % their total power equals the note's own power before the harmonic-range band-pass, at any Character.
- **Generator:** the low band (25 Hz–150 Hz) goes through a pair of allpass chains that are 90° apart, with no delay.
  Their outputs give each instant's level and phase, and the block builds harmonics 2–5 from them. On a steady note
  that gives exactly those harmonics and no fundamental, at a level that follows the note exactly. Content high enough
  to alias never reaches the generator.
- **Phone preview:** a small-speaker model (24 dB/oct high-pass at 350 Hz, a +5 dB driver resonance at 900 Hz, a top
  roll-off at 9 kHz), mono. "Audible on phone" is the share of the sound's power that survives the preview, in dB over
  300 ms, with a 0–1 meter mapping (−60 dB empty, 0 dB full). It's an atomic the editor can poll.
- **Still to come:**
  - A control for the harmonic range's low corner (fixed at 120 Hz for now).
  - Choosing the default Amount and harmonic range by ear. Low E's harmonics 2–5 (82–206 Hz) sit mostly below a
    phone's band, so a higher default range low corner, or harmonics above the 5th, may translate better.

## Proof

All in `Tests/TranslateTests.cpp` (category `Translate`), at 48 kHz:

- *Low E harmonics*: a 41.2 Hz sine at −6 dBFS gives harmonics 2–5 within 0.01 dB of the stated levels (bound
  0.25 dB). The fundamental is −63.7 dB below the strongest harmonic (bound −60 dB), harmonics 6 and 7 −50.8 dB
  (bound −45 dB). The output responds at the first sample.
- *Level independence*: the same phrase 24 dB apart gives harmonics 0.0000 dB apart relative to the input, at
  Character 0, 0.5 and 1 (bound 0.01 dB).
- *Amount 0 is exact silence*: no non-zero sample, fresh or 1 s after turning Amount down while playing.
- *Harmonic range*: moving the low corner 60 → 240 Hz moves low E's 2nd harmonic −17.58 dB (analytic −17.56). Moving
  the high corner 4 kHz → 600 Hz moves A's 5th −2.32 dB (analytic −2.32). Bound ±0.3 dB.
- *Aliasing*: a bright 196 Hz note (60 partials up to 11.8 kHz) at 0.9 peak, Translate 100 %, widest range: inharmonic
  content −150 dB re the harmonics (bound −100 dB).
- *Smoothing*, *chunk invariance* (blocks of 1/17/64/4096 bit-identical through setting changes), *no allocations*,
  *non-finite recovery* (a NaN or Inf sample outputs 0, then the block runs exactly like a fresh one), *denormal
  tails* (exact zero after 10 s of silence).
- *Phone preview*: 41 Hz −74.3 dB, 100 Hz −43.5 dB, 900 Hz +5.0 dB, 16 kHz −16.6 dB. *Audible on phone*: low E alone
  reads −74.3 dB. With Translate 50 % it reads −42.0 dB (+32.3 dB, bound +25 dB), and at 100 % −31.2 dB.
- *CPU*: Translate 0.14 %, phone preview 0.04 % of one core (budgets 0.5 % / 0.3 %, plain Release only).
- The key tests were mutation-checked: each failed with its mechanism removed.

In the plugin, `Tests/WiringTests.cpp` (category `Wiring`), at 48 kHz:

- *Translate 0 is bit-identical*: with every other Translate and envelope-filter setting far from its default, the
  output matches an instance at the defaults sample for sample (DI and with a capture; 0 of 96000 samples differ).
- *Fundamental unchanged, harmonics added, Amount law*: a 55 Hz note keeps its fundamental within 0.2 dB at 100 %.
  The 3rd harmonic is −8.3 dB re the fundamental at 100 %, −20.3 dB at 50 % (the −12 dB square law), −159.8 dB at 0 %.
- *The tap is the clean band*: a 110 Hz note's 330 Hz harmonic is −19.3 dB with Split at 1 kHz and −45.9 dB with
  Split at 50 Hz, where the note is out of the clean band (tapping the full-range signal instead fails: −26 dB).
- *After the sum*: Amp mode with a silent capture still carries the harmonics.
- *The gate closes Translate*: a 55 Hz note at −12 dBFS, then the same note at −52 dBFS (below a −40 dB threshold),
  Range −30 dB, Release 100 ms, Translate 100 %. Once the gate has closed, the note is −30.00 dB against the gate off
  and its 110 + 165 + 220 Hz harmonics −30.00 dB (bound: within 1 dB of the note's drop); while the gate is open the
  harmonics change 0.000 dB (bound 0.05 dB). Gate off: the output is bit-identical whatever the gate's settings (0
  samples differ). Mutation-checked: without the gate's gains on the harmonics, they drop −0.00 dB; harmonics gated by
  the detector even with the gate off differ in 50560 samples.
- *Phone preview*: on, 41 Hz drops −74.3 dB and 1 kHz rises +4.6 dB; it's absent from the saved state, Off in a new
  instance and after a restore (mutation-checked: without the reset on restore the test fails). *Audible on phone*
  for a low E: 0 % bare, 33 % with Translate 60 %. *Labelled on the panel*: the toggle reads "Phone preview" with
  a visible "affects the output" line under it, which while on names the output and renders in the warning colour
  (mutation-checked: with the line blank the test fails).
- *Real-time*: automation of every new parameter each block, with listen and phone toggling: 0 allocations, no NaN.
  Bit-identical across block patterns 512 vs 1/17/64/4096/333 in two runs: X-ray with the gate on, and phone preview
  (mutation-checked: an X-ray that resets on short blocks differs in 93580 samples). Latency unchanged at 44.1, 48
  and 96 kHz.

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."
Not separately confirmed, still open: Peter: the same riff on a phone, Translate off vs on; and the defaults on full-range speakers

## Changelog

- 2026-11-05 — N3 Translate page: Amount, Range, Character; the Phone preview becomes hold-to-listen (off on release,
  focus loss, hiding, closing) with the visible "affects the output" note; the phone-speaker graph (d800160).
- 2026-10-30 — Wired into the plugin: Translate taps the clean band after Low Glue and adds after the sum; phone
  preview as a never-saved runtime toggle with the "audible on phone" reading; parameters and the Extras area
  (1464fb4).
- 2026-10-30 — Review fixes: the harmonics follow the gate; the Phone preview's "affects the output" warning is
  visible on the panel; the chunking test covers X-ray (1464fb4).
- 2026-10-30 — The gate closes Translate too (maintainer ruling): the gate-closed test now measures the harmonics
  against the Range and checks gate off is untouched (1464fb4).
- 2026-10-30 — Translate and phone preview DSP blocks with tests; not wired yet (94c74fc).
