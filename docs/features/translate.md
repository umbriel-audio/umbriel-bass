---
id: translate
name: Translate
status: building
since: 2026-10-30
last-verified: 2026-10-30
---

# Translate

## What it does

Translate makes your low end audible on phones and laptop speakers. It adds harmonics of the notes you play, so your
ear hears the low note even on a speaker that can't play it. One knob, Translate 0–100 %. Advanced: harmonic range and
character. A Phone preview lets you hear what a phone does to your tone, with an "audible on phone" reading. It's for
monitoring only and never ends up in what you render or save. The DSP blocks are built and tested but not wired into
the plugin yet, so there's nothing to hear in a build so far.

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
  - Wiring (tap after Low Glue, harmonics added after the sum, preview on the monitored output only), parameters,
    state and the UI (Translate knob, Advanced drawer, Phone preview toggle, audible-on-phone indicator).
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

## Listening sign-off

pending (Peter: the same riff on a phone, Translate off vs on; and the defaults on full-range speakers)

## Changelog

- 2026-10-30 — Translate and phone preview DSP blocks with tests; not wired yet (uncommitted).
