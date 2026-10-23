---
id: amp-and-cab
name: Amp and cab
status: shipped
since: 2026-10-22 (a91785a)
last-verified: 2026-10-23
---

# Amp and cab

## What it does

Load any NAM capture of an amp or drive pedal, and a cab impulse response, and play through them. A2 captures
offer Full and Lite sizes: Lite sounds close and costs far less CPU. Changing a capture, an IR or the size while
you play fades smoothly, with no click and no dropout. Level matching keeps different captures at a similar
volume, so you judge tone, not loudness.

## Why it's built this way

- **Swaps crossfade over 30 ms instead of cutting.** A hard switch clicks, and the early build dropped a whole
  block of audio when a swap met the audio thread. Both the old and the new model run during the fade, so the
  change is smooth on a held note.
- **Full/Lite builds a second copy rather than resizing the live one.** Resizing in place isn't safe while audio
  runs. So the plugin loads a fresh copy at the new size off the audio thread and crossfades to it.
- **Full/Lite only for A2 files.** Other resizable model types free memory on the audio thread when they switch
  size, which can cause dropouts. They play at full size, and the switch is greyed out.
- **Level matching uses the capture's own loudness data**, aimed at the same reference level as the official NAM
  plugin, so captures from different people sit together.

## How it works

- **Load Model…** (`.nam`, A1 or A2) and **Load IR…** (`.wav`, mono or stereo, any sample rate, short or long);
  **Clear** empties a slot. The slot shows the file name and model details.
- **Input** (-24 to +24 dB, default 0) and **Output** (-40 to +12 dB, default 0).
- **Normalize** (default on): applies the capture's loudness gain. Captures without loudness data play as they are.
- **Cab IR** (default on): bypasses the IR without unloading it.
- **A2 size**: Full (default) or Lite. Enabled only when an A2 capture is loaded.
- Mono in (a stereo input is summed), the same signal on both outputs.
- A file that won't load shows an error and the current model keeps playing.
- If the capture file disappears before a Full/Lite switch, the current size keeps playing, the panel says so
  ("Still playing Full: couldn't reload …"), and it retries when the file is back.

## Proof

- "Swaps crossfade: monotonic 20-50 ms raised cosine, no silent block, no allocation (48 and 96 kHz)" (fade set
  to 30 ms); "Swaps from another thread never silence the output".
- "Full/Lite switch crossfades to a second prepared A2 instance without allocating"; "Full/Lite switch with the
  model file gone: Full keeps playing and is what's reported, then retries"; "Full and Lite produce different,
  valid output".
- "Non-A2 slimmable models don't offer Full/Lite": without that guard, 216 audio-thread heap operations
  (mutation check).
- "A2 example model loads as slimmable at 48 kHz"; "A1 model loads and is not slimmable"; "Rejects a bad file and
  keeps the current model"; "Normalize applies the model's loudness".
- CPU, A2 example model at 512-sample blocks: Full 2.6% of one core, Lite 1.1% (UmbrielBassBench).

## Listening sign-off

pending

## Changelog

- 2026-10-22 `a91785a` — model and IR loading, Full/Lite, loudness normalisation, input/output gain.
- 2026-10-23 `1ab733f` — lock-free swaps with a 30 ms crossfade; Full/Lite as a crossfaded swap; truthful size
  on a failed reload.
