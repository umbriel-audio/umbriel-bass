---
id: formats-and-platform
name: Formats, CPU and ASIO
status: shipped
since: 2026-10-22 (a91785a)
last-verified: 2026-10-23
---

# Formats, CPU and ASIO

## What it does

Umbriel Bass runs as a VST3 or CLAP plugin in your DAW, or as a standalone app on Windows. The standalone supports ASIO
for low-latency audio interfaces. It needs a CPU with AVX2 (most PCs from 2013-2015 onwards), which lets a full
A2 capture run at a few percent of one CPU core. It's free and open source.

## Why it's built this way

- **AVX2 required.** It makes the capture maths about a third cheaper. AVX2 has been standard since 2013-2015, and one
  fast build beats a slower build for everyone. Peter: "very ok it requires avx2".
- **ASIO in the standalone.** For practice and live use without a DAW, ASIO gives Windows
  interfaces low, stable latency.
- **AGPL-3.0-or-later.** Free and open source for good. Peter: "that license is fine".
- **CLAP as well as VST3.** CLAP is the open plugin standard, with hosts such as Bitwig and REAPER supporting it;
  it's the same engine, so a session sounds the same in either format.
- **Validated like a host would.** pluginval at its strictest level (VST3) and clap-validator (CLAP) run on every
  change.

## How it works

- Download the Windows build (VST3, CLAP + standalone); the VST3 goes in the system VST3 folder, the CLAP in the
  system CLAP folder.
- On a CPU without AVX2 the plugin won't load.
- Standalone: pick ASIO in the audio settings.
- macOS and Linux builds are not available yet (Linux runs in CI for testing only).

## Proof

- UmbrielBassBench, A2 example model at 512-sample blocks: Full 4.0% → 2.6% of one core with AVX2 (commit
  502e55f); Lite 1.1%.
- pluginval v1.0.4 passes at strictness 10 (commit f12cb15; a CI step on every change).
- "Audio device types include ASIO"; "Shipped Standalone contains JUCE's ASIO backend" (mutation-checked).
- "Shipped VST3 restores a session with an A2 model and matches in-process output".
- clap-validator 0.4.1 on the Release CLAP: 44 run, 31 passed, 0 failed, 1 warning, 12 skipped (a CI step on every
  change).
- "Shipped CLAP restores a session with an A2 model and matches in-process output": hosts the real `.clap`, restores
  a saved session, and matches in-process output within 1e-4 relative RMS (mutation-checked: removing the NAM core
  from the CLAP target makes it fail).

## Listening sign-off

n/a

## Changelog

- 2026-10-22 `a91785a` — VST3 + standalone on Windows; CI build.
- 2026-10-22 `502e55f` — AVX2 build (A2-Full 4.0% → 2.6%); pluginval strictness 10; ASIO in the standalone
  (JUCE 9.0.3).
- 2026-10-22 `f12cb15` — product named Umbriel Bass (Umbriel Audio); AVX2 requirement in the README.
- 2026-10-22 `4acfa12` — licence AGPL-3.0-or-later.
- 2026-10-23 — CLAP format (uncommitted).
