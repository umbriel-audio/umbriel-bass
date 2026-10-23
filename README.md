# Umbriel Bass

An open-source bass amp-modeling plugin (VST3, CLAP + standalone) by Umbriel Audio, built on
[Neural Amp Modeler](https://www.neuralampmodeler.com) (NAM), including NAM's **A2** architecture.

> **Status: proof of concept.** It loads NAM models and cab IRs and plays them with low CPU and no audio-thread
> allocations. Bass-specific tools (crossover blend, compressor, EQ, tuner) are next.

## Why

NAM captures real amps and pedals with remarkable accuracy, and thousands of community captures exist, many of
them bass rigs. What bassists still need around those captures is a rig that respects the low end: a clean-low
blend, bass-tuned dynamics and EQ, and sensible cab defaults. This project aims to be that rig, in the open.

## Features

- Loads `.nam` models, including **A2** models with switchable **Full / Lite** sizes (Lite uses less CPU).
- Loads `.wav` cab impulse responses (mono or stereo, any sample rate).
- Runs models at any host sample rate. NAM models are trained at a fixed rate (usually 48 kHz), so the plugin
  resamples around the model and reports the added latency to the host.
- Loudness normalisation, so different captures sit at a similar level.
- Input and output gain; settings, model and IR are saved with your session.

Signal flow: `input gain → mono → NAM model → cab IR → output gain (+ normalisation)`

## Get it

Download the latest Windows build (VST3, CLAP + standalone) from the **Actions** tab: open the newest successful CI
run and grab the `umbriel-bass-windows` artifact. Copy `Umbriel Bass.vst3` to `C:\Program Files\Common Files\VST3`,
or `Umbriel Bass.clap` to `C:\Program Files\Common Files\CLAP` for CLAP hosts (e.g. Bitwig, REAPER).

Requires a 64-bit CPU with AVX2 (Intel Haswell / AMD Excavator, 2013–2015, or newer). On older CPUs the plugin
won't load.

Models: find bass amp and pedal captures on [TONE3000](https://www.tone3000.com). Look for A2 captures to get the
Full/Lite switch.

## Build from source (Windows)

Requires Visual Studio 2022 or 2026 with the **Desktop development with C++** workload.

```powershell
git clone --recursive <repo-url>
cd <repo>
./build.ps1 -Gates   # builds plugin, standalone and tests, then runs the tests in Release and Debug
```

Outputs land in `build/release/UmbrielBass_artefacts/Release/`. See [CONTRIBUTING.md](CONTRIBUTING.md) for more.

## Engineering notes

Real-time audio code fails in ways that are hard to hear in a quick test, so correctness is enforced with
automated tests that run on every pull request:

- **No allocations on the audio thread.** A custom allocation tracker hooks the C runtime heap in Debug builds,
  so even allocations inside the math library (Eigen) are caught. It's checked at multiple sample rates, block
  sizes, both IR convolution paths, and across a Full→Lite switch. A self-test proves the tracker can fail.
- **The shipped binary is tested, not just the code.** One test hosts the built `Umbriel Bass.vst3` the way a DAW
  does, restores a session that points at an A2 model, and checks the audio matches the in-process processor.
  This caught a real linker issue that unit tests missed. A second test does the same for `Umbriel Bass.clap`
  through a minimal CLAP host, and CI runs [clap-validator](https://github.com/free-audio/clap-validator) on it.
- **Lock-free model swaps.** New models are loaded and prepared off the audio thread, then swapped in by pointer.
  The audio thread only ever try-locks, so it never waits.
- **Mutation-checked regression tests.** Key tests were verified by temporarily reintroducing the bug and
  confirming the test fails.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the signal flow, threads and code layout.

## Roadmap

- [ ] Crossover blend: keep the low end clean, send the highs through the model
- [ ] Bass compressor and EQ
- [ ] Tuner
- [ ] macOS and Linux builds
- [ ] Measured latency verification for the resampling path
- [ ] In-app tone browsing via the TONE3000 API

## Credits and license

- [NeuralAmpModelerCore](https://github.com/sdatkinson/NeuralAmpModelerCore) by Steven Atkinson and contributors
  (MIT), including the A2 architecture developed with TONE3000.
- [JUCE](https://juce.com) (AGPLv3 / commercial).
- Eigen (MPL2), nlohmann/json (MIT), and AudioDSPTools (MIT) via NAM Core.

Versions, licences and copyright holders of everything bundled are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This project is licensed under the **GNU AGPL v3 or (at your option) any later version** (AGPL-3.0-or-later). See
[LICENSE](LICENSE).
