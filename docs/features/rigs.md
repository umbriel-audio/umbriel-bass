---
id: rigs
name: Rigs
status: building
since: 2026-11-05
last-verified: 2026-12-15
---

# Rigs

## What it does

A rig is a whole sound saved under a name: every setting plus which capture and cab IR it uses. The header shows the
current rig; `<` and `>` step through all rigs (and wrap around), clicking the name opens the rig browser (factory
rigs and your own, load with a click, delete your own), and Save keeps what you're playing as one of your rigs. Once
you change anything the rig sets, its name gets a `*`. Switching rigs never drops out or clicks, and lands at the same
level a fresh plugin with that rig would play at. Umbriel Bass ships with a DI starter rig (the sound of a fresh instance)
and seven more starter rigs that need no capture.

## Why it's built this way

- **A rig is a sound, not your setup.** Rigs never carry calibration or the bass profile ("switching profile
  re-targets every rig to that bass"), and they leave the player's own settings alone: Input trim, Quality
  (Full/Lite), Tuner Mute, the tuner's A4, Mute, Comp SC Listen, and the two bypasses Safe DI and True DI. A rig file
  still lists those keys at their defaults (the format writes every parameter) and applying ignores them.
- **Safe DI belongs to the player (decision, pending Peter's confirmation).** The spec pairs Safe DI and True DI as the
  two bypasses, and Safe DI is the emergency fallback for a misbehaving capture. So an engaged Safe DI stays engaged
  when you step rigs (the capture and Comp don't come back mid-gig), and a rig saved while in Safe DI doesn't carry it.
- **Gapless and level-consistent (±1.5 dB).** Applying a rig changes parameter values, and a different capture or IR
  goes through the same crossfaded load path as a manual load. Most parameters were already smoothed or crossfaded
  (gains, EQ and its on/off, Comp and its on/off, the gate, Mode and Blend, the split, phase, Level lock, the envelope
  filter, Translate). Three were plain switches until rigs could flip them in one step, and now fade too: Cab IR on/off
  crossfades over the slot's 30 ms (one transition at a time: one that arrives during a cab swap starts when that swap
  ends, before any newer swap; a swap that arrives during it waits for it), the Limiter on/off over 20 ms (while it fades, the output can pass -1 dBFS), and Comp Auto Gain glides its
  makeup gain like Comp's other settings. The Sub HPF still switches its corner at once: its state-variable filter
  keeps a valid state across a coefficient change, and the switch tests measure that switch as click-free.
- **References, never bytes.** A rig points at a capture by its SHA-256 (plus file name, and for TONE3000 models their
  ids and creator); the file is found in the local model store. Factory rigs may not reference community captures
  without permission, so the starter rigs are DSP-only. Peter's own pedal captures come later.
- **Exact recall.** A rig slot marked "none" empties that slot, so a rig always sounds like itself whatever played
  before. A rig whose capture is the one already playing keeps it (and its phase fit); a capture a rig loads is
  measured like a fresh load. Applying a rig sets its Mode as saved (a rig's capture never triggers DI -> Split).

## How it works

- **Factory rigs** are embedded in the plugin. Order: DI starter, Studio DI, Punchy Fingers, Slap, Round Flats, Funk
  Filter, Growl Filter, Phone-ready Translate. All DI mode, Limiter on. **Names and values are placeholders until
  Peter signs them off by ear.**
- **Your rigs** are JSON files in `<user app data>/Umbriel Audio/Umbriel Bass/Rigs`, one per rig, named after the rig
  (characters a file name can't hold become `_`, device names like `CON` get a prefix, names are capped at 64
  characters). Saves are atomic (a failed write leaves the old file). Files that don't parse are skipped. Saving
  under the name of one of your rigs asks before replacing it. Factory rigs can't be deleted or overwritten.
- **Missing capture:** the rig still loads, the slot shows the usual missing card (Locate... / Reconnect), and the rest
  of the chain keeps playing.
- **Sessions** remember the current rig (its id and name, as two optional attributes older builds ignore), so a
  reopened project shows the rig name and whether it was modified.
- **Format:** `umbriel-bass-rig` version 1 with additive `name`, `category`, `description`, and per slot `toneId`,
  `modelId` and `creator`; slot source `file`, `tone3000` or `none`; unknown keys kept.

## Proof

Category `Rig` (Tests/RigTests.cpp):

- CI rig validator: "Validator: the embedded factory rigs are exactly the library's order, and all parse",
  "...use only known IDs with in-range values, are DSP-only and fully described", "the DI starter is the Init sound",
  "every factory rig plays on a prepared processor: finite, sane level".
- "applyRig sets every rig parameter and leaves the per-player ones; calibration and profile untouched",
  "captureRig -> applyRig on a fresh instance reproduces the parameters and the capture", "the rig's Mode stands, a
  capture already playing keeps its fit", "a missing capture keeps the reference as a placeholder".
- Switch tests: "Switching between factory rigs..." (every neighbour pair plus two big jumps), "Switching to and from
  a rig with a capture (NAM example A2)" (incl. A2 -> wavenet.nam, another capture), "Switching rigs that keep the
  capture but change how it plays: Mode, split, phase, Level lock" (Split -> Amp, Split -> DI with the capture kept,
  Amp -> Blend, LR4 -> LR2, "A2 split, polarity Auto (inverted) -> Normal", "A2 Blend 50 %, Level lock on -> off"),
  "Switching rigs with a cab IR: loading one, swapping it, bypassing it, moving it", "Switching rigs that differ in
  Comp Auto Gain, the Limiter or the Sub HPF", the capture and cab cases at two tone phases (the switch at the start
  of a block and 448 samples later).
- The polarity and Level lock cases must change the sound (precondition: the settled output differs from the twin that
  stayed by more than -20 dB of its level), so they can fail on a missing fade. The earlier "polarity Auto ->
  Inverted" and "Level lock on -> off" at Split 50 % changed nothing (A2's fit already inverts its amp band; Level
  lock's gain is 1 at Split 50 % by definition). Now the polarity is forced opposite to the fit (changes the sound by
  +4.9 dB) and Level lock switches at Blend 50 % (gain 4.57 dB; -7.9 dB). Fading the amp band into its own inverse
  passes through no amp band half way, so the polarity case's dip is measured against the clean band alone (Amp
  Level -inf): at most 4.1 dB below it (bound 6 dB; -15.9 dB re the full steady sound).
- Cab slot bypass vs swaps (category `Engine`, Tests/EngineTests.cpp, a ModelSlot driven alone with DC in): "Cab slot:
  a swap posted during an un-bypass fade waits for it, then crossfades", "...a swap posted during a bypass fade waits
  for it, is taken bypassed, and plays on un-bypass", "...a bypass during a swap's crossfade waits for it to finish,
  then fades out", "...a bypass isn't held off by a swap arriving every block", "...rapid bypass toggles run one
  whole fade at a time and end at the last request", "...un-bypassing with a swap posted for the same block fades the
  new instance in from that block", "...clearing during an un-bypass or a bypass fade waits for it; the cleared slot
  passes through". Each checks the ordering at the sample a fade ends, no step beyond one 30 ms raised-cosine fade of
  the largest level change (measured up to 0.999x), no sample outside the levels faded between, 0 audio-thread
  allocations, nothing left pending or held, and every replaced instance retired exactly once.
- How a click is measured: a steady 110 Hz bass tone (Release, 48 kHz, 64-sample blocks) is switched between blocks,
  and from the switch's first sample (so a step at the block boundary counts) for 250 ms the largest second
  difference |x[i] - 2x[i-1] + x[i-2]| must stay under 1.5x what two unswitched references have at the same samples
  (a twin that stays on the old rig and a fresh instance on the new one) plus 0.005 (-46 dBFS). The floor admits
  Comp's control-grid staircase: its settings glide in 16-sample steps, and a big Comp change measures up to 0.0038.
  Measured: switches add at most 0.0038 (Comp Auto Gain on -> off); A2 rigs stay at their own steady 0.0036-0.005;
  the quietest block across a switch is at most 5.7 dB below the steady sound's quietest (A2 Split -> DI, the 40 ms
  mode crossfade; bound 6 dB); every switch settles within 0.19 dB of a fresh instance (bound 1.5 dB); 0 audio-thread
  allocations.
- "Rigs applied from the message thread while another thread plays": 18 applyRig calls (A2 and DSP-only rigs) while
  a second thread renders, so blocks see rigs half applied: no block more than 12 dB below the quietest rig's own
  quietest (measured 0.0 to -6.5 dB across runs; a dropped block reads as silence), largest kink 0.0047 against 2x the rigs' steady kink plus the floor (0.0133), 0
  allocations.
- Mutation-checked (each restored and re-run green): the mode/capture mix ramp cut to 1 sample (the change a review
  found the old step metric missed) fails A2 Split -> Punchy Fingers (kink 0.18 vs bound 0.010), A2 Split -> DI (0.49)
  and the cross-thread test (0.79); an instant Cab IR on/off fails "Cab IR off -> on" (0.195 vs 0.005) and "Cab IR
  off" (0.028); an instant Limiter on/off fails "Limiter on -> off (limiting)" (0.019 vs 0.010; an instant Limiter
  *on* isn't caught: it starts from rest and measures under the bound); an instant Comp Auto Gain fails (0.11 vs
  0.005); the Align stage's 50 ms structure crossfade cut to 1 sample fails the polarity case (kink 0.281 vs 0.0116);
  the mix ramp cut to 1 sample fails the Level lock case (0.058 vs 0.0108); in the cab slot, taking a swap during a
  bypass fade fails the swap-during-un-bypass, swap-during-bypass and clear tests (a step of 1.0 vs 0.0016), starting
  a bypass fade during a swap fails the bypass-during-swap, swap-stream and toggle tests, letting a newer swap go
  before a waiting bypass fails "a bypass isn't held off" (never bypassed), reversing a running bypass fade fails the
  toggle test (step 0.50), and not finishing an un-bypass's same-block swap at once fails the same-block test; Safe DI
  back in rigs fails "applyRig ... leaves the per-player ones" and "Safe DI stays engaged across rig
  steps"; the old iswprint()/trim() name cleaning fails the non-ASCII names test (U+2000A dropped); fixed accessible
  titles fail the header and browser accessibility checks. Earlier: an allocation in processBlock fails "no
  audio-thread allocations"; an applyRig that skips parameters at their default fails "within 1.5 dB".
- The Sub HPF switches its corner at once and measures click-free: 20 -> 35 Hz adds 0.0003 (bound 0.005).
- Starter rigs' level against the dry bass (the validator's log): -6.6 dB (Funk Filter) to +2.2 dB (Growl Filter)
  (2026-11-05, with the Detector low cut at 60 Hz; +2.3 dB before).
- Library: ordering and bad files, hostile names, non-ASCII names kept on every platform (a fixed character rule
  instead of the locale's iswprint()), atomic saves and factory rigs that can't be deleted; current rig, modified
  marker, save/overwrite/delete and session memory; header `<` `>` stepping and wrap, and its accessible title (the
  rig's name and "modified"); the rig browser, which announces the current rig.

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."
Not separately confirmed, still open: the eight starter rigs: names and values are placeholders for Peter's ear; also the new Cab IR on/off,
Limiter on/off and Comp Auto Gain fades, by ear while stepping rigs

## Changelog

- 2026-11-05 — N23: rigs wired end to end (apply/capture, library, factory starter rigs, header controls, rig
  browser, CI rig validator) (aadac67).
- 2026-11-05 — N23 review fixes: Cab IR on/off, Limiter on/off and Comp Auto Gain now fade; Safe DI is per-player;
  switch tests measure the block boundary against unswitched references, cover modes, cabs, Comp/Limiter/Sub HPF and
  a cross-thread apply; non-ASCII rig names; accessible rig names (aadac67).
- 2026-11-05 — Funk Filter and Growl Filter set the envelope filter's Detector low cut to 60 Hz (the new default, so
  every string sweeps alike); a rig file without the key now gets 60 Hz (858ae1b).
- 2026-12-15 — The switch tests give every auto-align fit the time to finish (600 s, as the auto-align tests do) and
  require the polarity case's fit to be a measured one. They compare instances that each fit the same capture; a fit
  that runs out of its 5 s (a Debug or sanitizer build, a busy runner) plays the polarity + delay fallback, which for
  the A2 example picks the other polarity, so instances stopped agreeing: CI's ASan/UBSan job failed "polarity Auto ->
  Inverted (block 7): the switch changes the sound" (-38 dB) on `97d3bbb`. Shown locally: with the new precondition
  and the old 5 s limit the Debug build fails it (the fit was a fallback). No product change (99034f1).
