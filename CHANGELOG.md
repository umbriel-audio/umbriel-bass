# Changelog

All notable changes to Umbriel Bass are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/)
(0.x releases are pre-releases: anything may still change). How a release is made: [RELEASING.md](RELEASING.md).

## [Unreleased]

## [0.1.0] - 2026-12-17

The first public pre-release. Windows x64 only (a CPU with AVX2); macOS and Linux builds come later.
The Windows builds are not code-signed yet, so SmartScreen warns before the first run ("More info", then "Run anyway").

### Added

- **Formats:** VST3 and CLAP plugins and a standalone app for Windows, as an installer (VST3, CLAP and standalone
  selectable, Start menu shortcut, uninstaller) or a plain zip.
- **Amp and cab:** load a NAM capture (including A2 captures, with Full and Lite sizes) and a cab IR; swaps are
  click-free, levels are matched, and damaged files are rejected with a plain reason.
- **Split amp:** a clean low band under any capture, with crossover, Low Glue, Grunt and Attack, Drive, cab placement
  (high band or whole rig) and Fizz; four modes (Split, Blend, Amp, DI) with Level lock; automatic phase matching of
  the two bands, plus manual Polarity, Rotate and Fine delay.
- **Hero display:** a sonar view of your low end with a draggable Split line, band level handles, sum health, and
  Solo Clean / Solo Amp / X-ray listening.
- **Dynamics:** a bass compressor before the amp (Smooth, Punch, Clean); a noise gate that closes the whole sound
  together without chatter on low notes; a zero-latency output limiter at -1 dBFS, a sub filter, and Safe DI and
  True DI bypasses.
- **Tone:** a preamp-style 4-band bass EQ; an envelope filter with four sounds (Funk, Growl, Tuba, Subtle); Translate,
  which adds harmonics so the low end stays audible on small speakers, with a phone preview.
- **Tuner** down to drop A, with mute.
- **Calibration and bass profiles:** play your loudest note once per bass, so Comp, Low Glue and Drive mean the same on
  every bass; profiles are kept per computer.
- **Rigs:** whole sounds saved under a name, with previous / next / save in the header and a rig browser; a DI starter
  and seven starter rigs; your own rigs on disk. Rigs reference captures and never bundle them.
- **TONE3000 (optional):** browse, sign in and download captures straight into the capture slot, when the build
  includes a TONE3000 key; otherwise the TONE3000 button is greyed out with "TONE3000 isn't configured in this build",
  and loading your own files works as usual.
- **First-run setup:** "Bass-ready" in five steps on a computer's first open (bass type, input trim, calibration, a
  starting rig); it can be skipped and run again from Settings.
- **Standalone practice app:** remembers your audio interface, input picker with a "no signal" hint, ASIO support,
  autosave and crash recovery, one-click Safe DI, True DI and Tuner Mute.
- **Sessions:** projects reopen exactly as saved; a local model store finds captures you moved or renamed; missing
  files keep their reference with Locate and Reconnect; optional embedding of your own files in the project.
- **Editor:** a designed main panel with light and dark themes, resizable, keyboard and screen-reader accessible, and a
  Dev panel with every parameter.
- **Trust:** truthful latency reporting at every sample rate, a fixed 48 kHz engine without aliasing at high host
  rates, and an audio thread proven free of allocations and locks in CI; validated with pluginval (strictness 10) and
  clap-validator.

### Known limitations

- Builds are unsigned (code signing is being set up).
- Windows only; the plugin won't load on a CPU without AVX2.
- Some sounds (split amp, phase matching, envelope filter, Translate, starter rigs) are still awaiting the
  maintainer's listening sign-off and may change.
