---
id: realtime-safety
name: Real-time safety
status: shipped
since: 2026-10-22 (a91785a)
last-verified: 2026-10-23
---

# Real-time safety

## What it does

Umbriel is built so it doesn't cause clicks, dropouts or stalls in your DAW, even while you load captures, switch
Full/Lite or change settings during playback. This is checked automatically on every change to the code, not
just by ear.

## Why it's built this way

- **The audio thread never allocates, frees or waits.** Those are the usual causes of a dropout that only shows up
  under load. Everything heavy (loading, preparing, deleting old models) happens on another thread; the audio
  thread only picks up finished work and fades to it.
- **Proven by tests that can fail.** A real-time rule you can't test drifts. Each check has a self-test that
  deliberately breaks the rule and must be caught, so a passing run means something.
- **Two independent checkers.** A custom allocation tracker on Windows (the Debug build also catches allocations
  inside the maths library), and Clang's RealtimeSanitizer on Linux, which also catches blocking calls.
- **The shipped plugin is tested, not just the code.** One test hosts the built VST3 the way a DAW does; it caught
  a linker problem that left the plugin unable to load models while unit tests still passed.

## How it works

- No controls.
- Odd or oversized host block sizes are split into chunks, with output identical to steady blocks.
- If the DAW calls the plugin while it's being re-prepared, that one block is silent rather than waiting.

## Proof

- "Audio thread does not allocate (incl. Full -> Lite switch)": 48 and 44.1 kHz, short and long IRs (both
  convolution paths), in Release and Debug; "Allocation tracker detects allocations (guards against a vacuous pass)".
- "Swaps crossfade: … no allocation"; "Retire queue full: the slot keeps the pointer, never frees on the audio
  thread, and drains after reaping".
- Linux CI (clang-21): the full test suite under ASan + UBSan and under RealtimeSanitizer; CI runs a deliberate
  violation that RTSan must catch (mutation-checked). No real-time violations found in product code (commit ca5298d).
- "Handles irregular and oversized host blocks"; "Chunked host blocks match a steady 512-sample render (48 kHz)".
- "Shipped VST3 restores a session with an A2 model and matches in-process output" (mutation-checked).

## Listening sign-off

n/a

## Changelog

- 2026-10-22 `a91785a` — allocation tracker with self-test; shipped-VST3 test; block chunking.
- 2026-10-22 `502e55f` — resampler that never allocates, locks, throws or prints on the audio thread.
- 2026-10-23 `1ab733f` — lock-free swaps; old models freed only on the message thread.
- 2026-10-23 `ca5298d` — Linux CI under ASan/UBSan and RealtimeSanitizer.
- 2026-10-23 — full default chain under an every-parameter-every-block automation fuzz with zero allocations; NaN guard
  quarantines a poisoned capture on the audio thread and resets it on the message thread (uncommitted).
