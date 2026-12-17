---
id: realtime-safety
name: Real-time safety
status: shipped
since: 2026-10-22 (7af72bf)
last-verified: 2026-11-05
---

# Real-time safety

## What it does

Umbriel Bass is built so it doesn't cause clicks, dropouts or stalls in your DAW, even while you load captures, switch
Full/Lite or change settings during playback. This is checked automatically by the test suite, which must pass
before every change is merged, not just by ear.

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
- **Long runs, every night.** Some problems only show up after an hour: slow memory growth, a rare glitch, a crash
  after the hundredth capture swap. A nightly soak plays an hour of audio at 64 samples while it automates parameters,
  swaps captures, opens the editor and restores the session, and checks the CPU budget and denormal behaviour too. It
  runs apart from the per-change checks, so they stay fast.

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
  violation that RTSan must catch (mutation-checked). No real-time violations found in product code (commit 1655535).
- "Handles irregular and oversized host blocks"; "Chunked host blocks match a steady 512-sample render (48 kHz)".
- "Shipped VST3 restores a session with an A2 model and matches in-process output" (mutation-checked).
- Nightly soak, lifecycle and perf (`UmbrielBassSoak`; `./build.ps1 -Soak` locally, `.github/workflows/nightly.yml` on
  CI, never in the per-change gates). The real processor at 48 kHz / 64 samples with a capture and cab: three random
  parameters automated every block, a capture swap every 10 s of audio (cab every 30 s), the editor opened or closed
  every 30 s, the session saved and restored every 60 s, with the audio and message threads running side by side.
  A shorter run shortens these intervals so each event still happens at least 4 times (the 60 s local run: swap every
  10 s, editor and state every 12 s), and every report says whether memory was judged and, if not, why.
  It fails on any audio-thread allocation, non-finite sample or NaN-guard trip, glitches (a block slower than its
  1333 us budget) above the allowed rate, a steady dropout (more than 10% of the seconds of audio holding a glitch,
  never fewer than 3 allowed), a burst (more than 8 glitches in any 1 s window), working-set growth above 32 MB, or a
  precondition miss (no capture loaded, swaps, editor opens or state restores not all happening, memory not judged
  where it can be, no audio out). Dev desktop (Ryzen 9 9950X3D, Release, AVX2), 3600 s of audio (2.7 M blocks) in 195 s: 0 allocations, 0 non-finite samples, 0 NaN-guard trips, 359 capture swaps, 60 editor opens (on screen), 59 session restores; block time mean 69 us, p99 198 us, p99.9 300 us, max 6.3 ms; 104 blocks over budget (0.004%, allowed 0.1%; the offline harness runs at normal thread priority next to the message thread's loads, so these are scheduling, not DSP); working set +10.7 MB over the hour.
- Lifecycle: 1000x instantiate / prepare / process / destroy (3.8 ms each, working set +1.4 MB) and 500x editor
  open / close (every 10th on screen; 4.0 ms each, +0.9 MB), against a 16 MB bound.
- Perf, default rig (split, A2 Full, Comp, 2048-tap IR, limiter) at 48 kHz / 64: 3.77% of one core playing against
  C1's 8% budget; 3.58% in silence after 60 s of decay (ratio 0.95, L5 allows 1.10). The nightly writes JSON and a
  summary table, and uses wider limits on shared CI runners (2x C1, L5 +25%, glitch rate 0.5%, glitchy seconds 50%,
  16 glitches per second), documented in the workflow. The rate alone would pass one dropout in every 200 blocks; the
  glitchy-seconds check fails it at either setting.
- Every check above is proven able to fail ("SelfTest" category): a run with no capture, an allocation inside the
  audio callback, a NaN in the output, over-budget blocks injected three ways (1% of blocks: rate; one in every 200:
  steady dropout, within the CI rate; 24 in 63 ms: burst), a deliberate 64 MB-per-sample leak, and extra work on
  silent blocks are each caught. The soak self-tests judge with the runner's own tolerances, so the nightly proves its
  faults fail under its CI limits (checked locally with the nightly's arguments; a too-loose limit, e.g.
  `--max-glitch-rate 0.05`, fails the rate self-test). Disabling each detector makes its self-test fail, and disabling
  the short-run interval scaling makes the 60 s soak fail on 0 state restores and unjudged memory (mutation-checked).

## Listening sign-off

n/a

## Changelog

- 2026-10-22 `7af72bf` — allocation tracker with self-test; shipped-VST3 test; block chunking.
- 2026-10-22 `6bf8ca6` — resampler that never allocates, locks, throws or prints on the audio thread.
- 2026-10-23 `4591b74` — lock-free swaps; old models freed only on the message thread.
- 2026-10-23 `1655535` — Linux CI under ASan/UBSan and RealtimeSanitizer.
- 2026-10-23 — full default chain under an every-parameter-every-block automation fuzz with zero allocations; NaN guard
  quarantines a poisoned capture on the audio thread and resets it on the message thread (`9d5ef1a`).
- 2026-10-30 — nightly soak (1 h of audio with automation, swaps, editor and state cycles), lifecycle (1000x / 500x)
  and perf (C1, L5) with self-tests, plus a sanitizer soak on Linux (fa58159).
- 2026-10-30 — soak review fixes: self-tests judge with the nightly's tolerances; short runs scale event intervals so
  state restores and the memory verdict always happen; steady-dropout and burst glitch verdicts beside the rate
  (fa58159).
- 2026-11-05 — processBlock times itself for the N3 CPU readout (AudioProcessLoadMeasurer::ScopedTimer: two clock
  reads and a try-lock); the readouts test proves zero allocations and bit-identical output with and without reading
  (d800160).
