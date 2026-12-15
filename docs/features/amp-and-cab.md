---
id: amp-and-cab
name: Amp and cab
status: shipped
since: 2026-10-22 (a91785a)
last-verified: 2026-12-15
---

# Amp and cab

## What it does

Load any NAM capture of an amp or drive pedal, and a cab impulse response, and play through them. A2 captures
offer Full and Lite sizes: Lite sounds close and costs far less CPU. Changing a capture, an IR or the size while
you play fades smoothly, with no click and no dropout. Level matching keeps different captures at a similar
volume, so you judge tone, not loudness. Every file is checked before it can reach the audio: the known ways a
damaged or hostile file can crash or overload the engine are rejected with a plain reason, and whatever was
playing keeps playing.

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
- **Every file is checked before it can play.** The NAM engine trusts its input: a capture with a cut-short weight
  list makes it read past the end of memory, and some settings make it divide by zero or allocate without limit.
  So the plugin checks the file first (size, nesting, every setting's range, per-channel activation slopes against
  their channel count, the weights and how many the architecture needs), then plays a short bass note through the
  built model, at each A2 size, before it is ever handed to the audio thread. Output that is NaN, silent or more
  than 40 dB louder than the input is refused. The checks cover the hazards found by reading the NAM engine and by
  fuzzing; they are a defence in depth, not a proof that no file can misbehave.
- **ConvNet captures are refused.** NAM's ConvNet allocates memory on every audio block, which can cause dropouts
  on the audio thread. ConvNet captures are uncommon (the standard NAM trainer presets are WaveNet) and get a
  plain "unsupported architecture" error.

## How it works

- **Load Model…** (`.nam`, A1 or A2) and **Load IR…** (`.wav`, mono or stereo, any sample rate, short or long);
  **Clear** empties a slot. The slot shows the file name and model details.
- **Input** (-24 to +24 dB, default 0) and **Output** (-40 to +12 dB, default 0).
- **Normalize** (default on): applies the capture's loudness gain. Captures without loudness data play as they are.
- **Cab IR** (default on): bypasses the IR without unloading it.
- **A2 size**: Full (default) or Lite. Enabled only when an A2 capture is loaded.
- Mono in (a stereo input is summed), the same signal on both outputs.
- A file that won't load shows an error and the current model keeps playing. Errors say what is wrong in plain
  words, for example "This capture's file is damaged (truncated weights)", "This capture uses an unsupported
  architecture ("X")", "The file is too large (17.0 MB, the limit is 16 MB)", "This capture failed its test render
  (its output contains NaN or infinity)", "This impulse response is too long (10.0 s, the limit is 3 s)".
- Limits: 16 MB per file, 1,000,000 weights, 128 channels (also LSTM hidden size), kernel size 64, dilation
  16384, 64 layers, model rate 8-384 kHz; WaveNet receptive field 131072 samples, Linear captures 262144 taps
  (LSTM has no receptive-field limit: its cost depends on its size, not on history); IRs up to 3 s and 262144
  samples.
- If the capture file disappears before a Full/Lite switch, the current size keeps playing, the panel says so
  ("Still playing Full: couldn't reload …"), and it retries when the file is back.
- Every file that loads is also copied into the local model store, so a project finds it after the original moves.
  A capture or IR a project can't find anywhere leaves its slot missing: the chain keeps playing in DI, and the
  slot keeps the file's name for a "Locate / Reconnect" placeholder (see [Session recall](session-recall.md)).
- The capture slot can also load a capture from TONE3000 (see [TONE3000 browse](tone3000.md)).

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
- Model robustness: "Fuzz corpus: >= 200 deterministic cases; each loads and validates or is rejected readably":
  355 generated cases (truncation, bit flips, deleted, duplicated and retyped keys, out-of-range sizes, short and
  long weight lists, NaN/Inf/overflowing weights, PReLU activations with empty, short and long slope lists, wrong
  architecture names, deep nesting, huge arrays and files, empty files, binary garbage, damaged IRs): 66 load and
  pass an independent 1 s render, 289 are rejected with a readable error, none crash or hang (slowest 0.3 s in
  Release, 2.6 s in Debug). Plus 24 hand-written fixtures,
  the validation render on its own, and "A bad file loaded through the processor leaves the current model
  playing". Mutation checks: without the validation render, the exploding, overflowing and silent fixtures load,
  12 fuzz cases fail the independent render (NaN output, peaks up to 1e24) and the processor plays the exploding
  capture; without the weight-count check, a short weight list makes NAM read past the end of its buffer and the
  run crashes; without the layer-size check, a capture missing its condition model trips an out-of-bounds matrix
  product in NAM (Debug assertion); without the slope check, the empty-slopes fixture and fuzz cases crash the run
  with an integer divide by zero (0xC0000094) and a two-slope PReLU on one channel loads; with ConvNet allowed
  again, the ConvNet fixture loads.
- Load time with validation (Release): A2 example model 26 ms (both sizes rendered), A1 standard 33 ms.
- CPU, A2 example model at 512-sample blocks: Full 2.6% of one core, Lite 1.1% (UmbrielBassBench).

## Listening sign-off

General pass approved by Peter, 2026-12-15, from his own listening and testing on an earlier build (the visual pass
since then changed no sound): "it was all good as far as i could tell. it made my tone better and the controls worked."

## Changelog

- 2026-10-22 `a91785a` — model and IR loading, Full/Lite, loudness normalisation, input/output gain.
- 2026-10-23 `1ab733f` — lock-free swaps with a 30 ms crossfade; Full/Lite as a crossfaded swap; truthful size
  on a failed reload.
- 2026-10-23 — robust loading: every file checked and test-rendered before it can play; readable errors;
  per-channel PReLU slopes checked; ConvNet captures refused (`c396a23`).
- 2026-10-29 — loaded files are kept in the local model store; missing files leave a placeholder slot and the
  chain plays in DI (96601fb).
- 2026-12-15 — The capture's description reads in a player's words: "A2 · 48 kHz · Full/Lite · loudness -26.4 dB"
  (was NAM's class name "SlimmableContainer" with "|" separators); the chain row shows the first two parts. On the
  chain row the Amp + Cab lanes are drawn as one signal path and follow what plays (see [Editor](editor.md)).
  `ChainRow` "The Amp + Cab lanes follow what plays..." (b1e71f4).
