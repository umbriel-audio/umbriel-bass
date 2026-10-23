# Feature registry

One file per user-facing feature: what it does, why it's built that way, and the proof. It feeds user docs,
release notes and announcements, so it's written for players first and kept short.
**Closeout rule:** a feature isn't done until its file (changed sections, a dated changelog line with the commit
hash, status, last-verified) and its line below are updated. New files start from [TEMPLATE.md](TEMPLATE.md).
Status: **shipped** (in the build and reachable) · **building** (in progress, or built and tested but not yet wired into
the plugin) · **planned** (1.0 scope, no file yet).

## Rig

- [Amp and cab](amp-and-cab.md) — load a NAM capture and a cab IR; A2 Full/Lite; click-free swaps; level matching — shipped
- Split amp — clean low band under any capture, 4 modes, auto phase-match, sum-health display — planned
- Phase alignment — measures the capture and fits the correction so the clean and amp bands add without a notch; built and tested, not yet wired into the plugin — building
- Cab placement — cab on the high band only or on the whole rig — planned
- Rigs — saved and curated starting points that reference captures, never bundle them — planned
- TONE3000 browse — optional in-app capture browser — planned

## Dynamics

- Comp + Low Glue — a bass compressor before the amp (Smooth/Punch/Clean) and a glue compressor on the low band; built and tested, not yet wired into the plugin — building
- Gate — noise gate that closes the clean and amp bands together, without chatter on low notes; built and tested, not yet wired into the plugin — building
- Output limiter — zero-latency limiter at -1 dBFS, on by default — planned

## Tone

- Bass EQ — post-amp, preamp-style 4-band EQ (Bass, Low-mid, High-mid, Treble) with a live curve; built and tested, not yet wired into the plugin — building
- Grunt / Attack — low and high shelves into the amp capture — planned
- Translate — harmonics that make the low end audible on small speakers, with a phone preview — planned
- Envelope filter — 4 Sounds, before the split — planned

## Setup

- Tuner — tracks down to low B and drop A, with mute; built and tested, not yet wired into the plugin — building
- Calibration and bass profiles — "play your loudest note" once per bass — planned

## Platform

- [Formats, CPU and ASIO](formats-and-platform.md) — VST3, CLAP and standalone on Windows, ASIO, AVX2 requirement, CPU cost — shipped
- DSP block library — internal building blocks (crossover, filters, limiter) for the features above; not user-facing — building

## Trust

- [Latency and sample rates](latency-and-sample-rates.md) — truthful latency, fixed 48 kHz engine, no aliasing at high host rates — shipped
- [Session recall](session-recall.md) — sessions reopen exactly; missing files keep their reference — shipped
- [Real-time safety](realtime-safety.md) — no dropouts from memory or locking on the audio thread, proven in CI — shipped
