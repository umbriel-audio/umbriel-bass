---
id: output-limiter
name: Output limiter and safety
status: shipped
since: 2026-10-23
last-verified: 2026-10-29
---

# Output limiter and safety

## What it does

Protects your ears and your speakers. A zero-latency limiter keeps the output at or below -1 dBFS, and it's on
by default. If anything in the chain ever produces a broken signal (NaN or infinity, usually a misbehaving
capture), the output mutes instantly, the capture is reset and comes back by itself, and the panel shows that
the guard tripped. Sub-bass rumble and DC offset are filtered out before anything else sees them. **Safe DI**
drops back to your clean DI if a capture or compressor setting sounds wrong; **True DI** goes further and
plays your bass with nothing but the input trim, the sub filter and the output safety.

## Why it's built this way

- **Zero latency**, so the limiter never changes what you feel under your fingers; with no lookahead, the first
  sample of a sudden peak is shaped by a soft knee rather than clipped hard.
- **On by default**: a fresh instance must never be able to blast a monitor.
- **Reset off the audio thread.** Resetting a capture isn't safe while audio runs, so on a trip the audio thread
  only stops using the capture (passing your DI through meanwhile) and hands it to the plugin's background timer,
  which resets it and fades it back in. Nothing is allocated or freed on the audio thread.
- **Sub HPF at 24 Hz by default** (20 / 24 / 30 / 35 Hz, 24 dB/oct) keeps low B (30.9 Hz) at full strength while
  removing rumble; a DC blocker removes offset from interfaces and preamps.

## How it works

- **Limiter** on/off (default on); the readout shows its gain reduction. The **Output** level comes after the
  limiter, so turning Output above 0 dB raises the ceiling with it.
- **NaN guard**: always on, mutes for 50 ms, then fades back over 10 ms. "NaN GUARD TRIPPED" shows for 3 s.
- **Sub HPF**: 20 / 24 / 30 / 35 Hz (default 24). DC block: always on.
- **Safe DI** (default off): crossfades the capture out over 20 ms and bypasses Comp. With the split amp it
  crossfades to the full-range DI path. The cab, gate, EQ, limiter
  and NaN guard stay in. Once the capture is fully out it can't reach the output at all, so a capture that breaks
  while you're in Safe DI doesn't trip the guard. The split's filters after the capture are cleared meanwhile, so
  if a healthy capture replaces the broken one, leaving Safe DI plays it without a trip; if the capture is still
  broken when you leave Safe DI, the guard catches and resets it as usual.
- **True DI** (default off; Peter, 2026-10-29: "yep, perfect, this is the plan"): crossfades over 20 ms to the
  signal right after the input trim, calibration, Sub HPF and DC block, bypassing Comp, the split, the capture, the
  cab, the gate and the EQ. The limiter, NaN guard, Output level and Mute stay. It wins when Safe DI is on too. With
  a capture or cab that resamples itself loaded, the dry signal is delayed by the same amount (also while the cab is
  bypassed), so timing stays where the reported latency says; loading, clearing or bypassing them never makes that
  delay jump (it crossfades over 30 ms). If the capture (or cab) breaks while True DI is fully on, nothing you hear is muted:
  the bypassed chain is cleared and the capture and cab are quarantined and reset as the guard would do, and the
  flag shows.
- A host that sends NaN in the input is cleaned before the engine (non-finite samples become silence).

## Proof

- "S5: the limiter keeps a +12 dB burst at or below -1 dBFS, and is on by default": peak out -1.000 dBFS on a
  +12 dBFS burst, across 37, 512 and 1-sample host blocks. Skipping the limiter fails it (+12 dBFS out; mutation
  check).
- "S5: NaN from the model mutes, resets the model, raises the flag and recovers": the tripped block is silent,
  the trip count rises once, the DI plays meanwhile, the model is reset and plays at its level again. Without
  the quarantine the guard trips on every block (39 trips) and the model never comes back (mutation check). The
  trip, the passthrough and the recovery allocate nothing on the audio thread (an allocation added to the
  quarantine is caught: 2 heap operations; mutation check).
- "S5: a second NaN before the first reset is handled: the newer model is reset once there's room" (mutation
  check: without the retry the newer model stays silent). No allocation on this path either (mutation check: 4).
- "S4: hot B0 sweep with sub-bass rumble and a DC offset: DC < -60 dBFS, energy below 20 Hz < -40 dB": a
  30.9-120 Hz sweep at 0.85 peak plus an 8 Hz rumble at -12 dBFS and a 0.1 DC offset. Without a capture: DC
  below -150 dBFS, -48.5 dB below 20 Hz, rumble down 39.6 dB (matching the filters' expected 39.6 dB). With
  `A2.nam` loaded (it comes after the DC block, so this checks the DC the capture adds itself): DC -72.3 dBFS,
  -51.2 dB below 20 Hz. Removing the Sub HPF fails it (-10.5 dB below 20 Hz, rumble down 1.4 dB); removing the
  DC block fails the rumble check (38.2 dB; mutation checks).
- "Sub HPF: each setting (20 / 24 / 30 / 35 Hz) gives its 4th-order Butterworth response at 20 Hz": -3.27,
  -7.51, -14.52 and -19.76 dB, each within 0.01 dB of the expected response. Removing the Sub HPF fails all four
  (-0.26 dB each; mutation check), as would a wrong setting-to-Hz mapping.
- "Safe DI bypasses Comp and the capture, keeps the limiter" (mutation check: ignoring Safe DI fails it).
- "Safe DI keeps a capture's NaN out: no guard trip, clean DI out, no allocation": with the old mix (amount x
  capture) the guard trips and the model is quarantined (mutation check).
- "Automation fuzz: every parameter changed every block, no allocation, no NaN, no guard trip": 0 allocations;
  an allocation added to the engine is caught (1618 allocations; mutation check). Debug builds also catch malloc.
- "No parameter changes the latency (reported, and the measured onset at 48 kHz)": every new control at both
  range ends; a one-sample delay slipped in when the limiter is off is caught (mutation check).

- "True DI = trim, Sub HPF, DC block and limiter only, with Comp, split, capture, cab, gate and EQ strongly
  colouring": identical to a plain input path (max difference 0.0) while the coloured chain differs by 0.91; same
  with Safe DI on too. "True DI toggles crossfade without a click or a silent block".
- "True DI lines up with the reported latency when the capture or the cab resamples itself (44.1 kHz models)":
  48 and 44.1 kHz hosts, a 44.1 kHz capture, cab, or both: measured = reported within 0.3 samples with True DI on and
  off (e.g. 66 reported, 66.09 measured with both at 48 kHz). Without the dry-path delay True DI comes out 30-66
  samples early (mutation check).
- "NaN while Safe DI hides the split: no NaN left in its filters; a healthy capture plays on release, a broken one
  is quarantined": no trip, no quarantine and no silent block when a healthy capture replaced the broken one (it
  plays at its -6.02 dB); the guard trips once and the capture comes back when it was still broken. Without
  clearing the split's filters the release trips the guard, mutes and quarantines the healthy capture (mutation
  check).
- "NaN while True DI hides the processed path: quarantined without a mute, nothing left to come back on release":
  the dry output keeps playing, the flag counts once, the capture and cab are quarantined and reset, and releasing
  True DI plays them again (-12.03 dB) with no trip or silent block. Without the hidden-path reset nothing is
  quarantined and the release trips the guard with a 50 ms mute (mutation check).

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."

## Changelog

- 2026-10-23 — Output limiter, NaN guard with model reset, Sub HPF, DC block and Safe DI wired into the plugin
  (`c396a23`).
- 2026-10-29 — True DI (96601fb).
- 2026-10-29 — No NaN left in the bypassed chain under Safe DI or True DI; True DI quarantines a broken capture or
  cab without muting; True DI timing tested with self-resampling models (96601fb).
- 2026-10-29 — True DI no longer clicks when a self-resampling cab or capture is loaded, cleared, bypassed or
  quarantined (its dry delay follows the loaded models and crossfades), and stays on the reported latency with the
  cab bypassed; the NaN flag counts only resets that quarantined a model (96601fb).
