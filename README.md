# Umbriel Bass

A free, open-source bass rig for Windows by Umbriel Audio: a VST3 and CLAP plugin plus a standalone practice app,
built on [Neural Amp Modeler](https://www.neuralampmodeler.com) (NAM). Its website is
[umbrielaudio.com](https://umbrielaudio.com).

You bring a NAM capture of an amp or drive pedal, from your own files or from TONE3000. Umbriel Bass wraps it in what a
bass needs: a clean low end under the drive, compression that copes with low strings, a bass EQ, a cab, a tuner and
levels that stay put when you switch things. Calibrate it once per bass and the Comp and Drive controls mean the same
thing on every bass you own.

![The Umbriel Bass editor: the low-end view and tuner on top, the signal chain in the middle, the Amp + Cab page below](docs/images/editor.png)

> **Status: pre-release (0.x).** Everything below is in the build and passes the automated tests. Features marked
> **New; tuning in progress** work, but their sounds are still being checked by ear and their defaults may change.
> TONE3000 has so far been tested only against a stand-in for the service, and release builds may ship with it
> switched off (see [TONE3000](#tone3000)). The [feature registry](docs/features/README.md) shows each feature's
> status.

## Features

**Rig**

- [Amp and cab](docs/features/amp-and-cab.md): load a NAM capture (`.nam`, A1 or A2) and a cab impulse response
  (`.wav`). A2 captures offer Full and Lite sizes. Swaps fade over 30 ms, with no click and no dropout.
- [Split amp](docs/features/split-amp.md): the low end stays clean below a split you can drag (150 Hz by default)
  while the capture drives the band above. Modes Split, Blend, Amp and DI; Level lock keeps each mode at the same
  loudness; auto phase-alignment lines the two bands up when a capture loads. Solo Clean, Solo Amp and X-ray let you
  hear each part. **New; tuning in progress**: the default split, Low Glue and auto phase-alignment are still being
  checked by ear.
- [Rigs](docs/features/rigs.md): whole sounds saved under a name, stepped with `<` `>` in the header. Eight starter
  rigs that need no capture, and your own. **New; tuning in progress**: the starter rigs' names and sounds may change.
- [TONE3000](docs/features/tone3000.md) (optional): browse, sign in and download a capture straight into the capture
  slot. **New; not yet tried with real TONE3000 accounts**, and only in builds made with a TONE3000 key; today's
  release builds don't have one (see [TONE3000](#tone3000)).

**Dynamics and tone**

- [Comp](docs/features/comp.md): a bass compressor before the amp, with Smooth, Punch and Clean styles.
- Low Glue: a one-knob leveller on the clean low band (part of the [split amp](docs/features/split-amp.md)).
  **New; tuning in progress.**
- [Envelope filter](docs/features/envelope-filter.md): Funk, Growl, Tuba and Subtle sounds that follow your playing.
  **New; tuning in progress**: the four Sounds are starting values.
- [Bass EQ](docs/features/bass-eq.md): Bass, Low-mid, High-mid and Treble after the amp.
- [Translate](docs/features/translate.md): adds harmonics so your low end can be heard on phones and laptops, with
  a phone preview. **New; tuning in progress.**

**Safety, setup and trust**

- [Gate and tuner](docs/features/gate-and-tuner.md): a noise gate that doesn't chop low notes; a tuner down to drop
  A, with Tuner Mute.
- [Output limiter and safety](docs/features/output-limiter.md): a zero-latency limiter at -1 dBFS (on by default),
  a guard against broken signals, Safe DI and True DI.
- [Calibration and bass profiles](docs/features/calibration.md): play your loudest note once per bass.
- [First-run setup](docs/features/first-run.md): five short steps to a calibrated bass and a starting rig. **New**:
  its steps may still change.
- [Session recall](docs/features/session-recall.md): projects reopen exactly; moved files are found again; missing
  ones can be located or reconnected.
- [Latency and sample rates](docs/features/latency-and-sample-rates.md): the delay reported to your DAW is the real
  one, and it doesn't change when you load a capture.
- [Standalone practice app](docs/features/standalone.md): ASIO, remembers your interface, an input picker, autosave
  and crash recovery.
- [Formats, CPU and ASIO](docs/features/formats-and-platform.md): VST3, CLAP and standalone; a full A2 capture costs
  a few percent of one CPU core.

The [user guide](docs/user-guide.md) walks through the editor and every control, with screenshots. Questions: see the
[FAQ](docs/FAQ.md). How it's built: [Architecture](docs/ARCHITECTURE.md).

## Get it

Releases are on the repository's [Releases page](https://github.com/umbriel-audio/umbriel-bass/releases). Each
release has two downloads and a checksum file (`<version>` is the release number, for example `0.1.0`):

| File | What it is |
|---|---|
| `UmbrielBass-<version>-windows-x64-setup.exe` | Installer. Puts the VST3 in `%CommonProgramFiles%\VST3`, the CLAP in `%CommonProgramFiles%\CLAP` and the standalone app in `%ProgramFiles%\Umbriel Audio\Umbriel Bass`, and adds a Start menu shortcut and an uninstaller. You choose which parts to install. |
| `UmbrielBass-<version>-windows-x64.zip` | The same programs to copy by hand: `Umbriel Bass.vst3`, `Umbriel Bass.clap`, `Umbriel Bass.exe` (standalone), plus `LICENSE`, `THIRD_PARTY_NOTICES.md` and `INSTALL.txt`. |
| `SHA256SUMS.txt` | The SHA-256 checksum of each download, so you can check yours is the file the project published. |

Installing from the zip by hand (its `INSTALL.txt` has the same steps):

1. Right-click the zip, choose **Properties**, tick **Unblock** and click **OK**, then extract it. Windows marks
   downloaded files, and some hosts refuse plugins that still carry the mark.
2. Copy the whole `Umbriel Bass.vst3` folder (it's a folder, not a single file) into
   `C:\Program Files\Common Files\VST3`.
3. Copy `Umbriel Bass.clap` into `C:\Program Files\Common Files\CLAP` (create the `CLAP` folder if it isn't there).
4. Put `Umbriel Bass.exe`, the standalone app, in any folder you like and run it from there.
5. Rescan plugins in your DAW.

Copying into Program Files needs administrator rights; Windows will ask.

**The builds aren't code-signed yet.** When you run the installer or the standalone app, Windows SmartScreen may show
**"Windows protected your PC"**. Windows shows this for unsigned downloads; code signing is planned. Only go past it
for files you downloaded from this project's [Releases page](https://github.com/umbriel-audio/umbriel-bass/releases),
never from a copy somewhere else. To be sure, compare the file's checksum with the one in that release's
`SHA256SUMS.txt`, for example in PowerShell: `Get-FileHash .\UmbrielBass-<version>-windows-x64-setup.exe`. Then
click **More info**, then **Run anyway**.

**System requirements**

- Windows 10 or 11, 64-bit.
- A CPU with AVX2 (Intel Haswell / AMD Excavator, 2013-2015, or newer). On older CPUs the plugin won't load.
- A VST3 or CLAP host, or the standalone app. For the standalone, an audio interface with an ASIO driver is best.

macOS and Linux builds aren't available yet. Which DAWs have been tried so far is in [docs/HOSTS.md](docs/HOSTS.md).

## First run

1. **Setup.** The first time you open Umbriel Bass on a computer, a short setup asks whether your bass has passive
   or active pickups, helps you set the input trim, calibrates the bass (play your loudest note for about two
   seconds) and lets you pick a starting rig. **Skip setup** leaves everything as it was. Run it again any time from
   **Settings > Set up Umbriel...**.
2. **Calibrate more basses** from the header's Bass profile picker (**Calibrate new bass...**) or the **Calibrate**
   button in the Input module. Each bass gets its own profile; pick another profile when you switch basses.
3. **Load a capture** with **Load...** on the Capture card, or with its TONE3000 button in builds that have it
   (see [TONE3000](#tone3000)). Your first capture switches the rig from DI to Split mode.
4. **Try the starter rigs** with `<` and `>` in the header. They need no capture. Their sounds are new and still
   being tuned.

The standalone app starts with its input muted to avoid feedback: open **Options > Audio/MIDI Settings**, pick your
interface (ASIO if it has it) and untick **Mute audio input**.

**Where your files live.** Everything Umbriel Bass keeps for you is in `%APPDATA%\Umbriel Audio\Umbriel Bass`:

| Folder or file | What |
|---|---|
| `Rigs\` | your saved rigs, one `.json` file each |
| `profiles\` | your bass profiles (calibration) |
| `models\` | a copy of every capture and IR you've loaded, so projects find them after the originals move |
| `ui-settings.xml` | theme, editor size, whether setup has run |
| `standalone\` | the standalone app's settings and autosaves |

The uninstaller never deletes this folder.

## TONE3000

[TONE3000](https://www.tone3000.com) hosts thousands of community NAM captures, many of them bass amps and pedals.
Umbriel Bass is built to load one directly: click the TONE3000 button on the Capture card, sign in with your TONE3000
account in your browser, pick a capture on TONE3000's page, choose a model from the pack, and Umbriel Bass downloads it
into the capture slot. Projects store which tone and model you used, never the file itself, and offer **Download
again** if the file isn't on the computer any more.

> **Status: new, not yet tried with real accounts.** So far this flow has been tested only against a stand-in for
> the TONE3000 service; a trial with real TONE3000 accounts is still to come.

It's optional: nothing else in Umbriel Bass uses the internet, and loading your own files works the same either way.

A build needs a TONE3000 **publishable key** for this. Without one the button is disabled and the card says
"TONE3000 isn't configured in this build". **Today's release builds don't include a key**, so in a downloaded
release you'll most likely see that message. You can still download a capture from the TONE3000 website and load it
with **Load...**. To use your own key, pass `-DUMBRIEL_T3K_PUBLISHABLE_KEY=...` when configuring CMake, or set the
`T3K_PUBLISHABLE_KEY` environment variable before starting the host or app. No key is ever committed to this
repository.

## Build from source (Windows)

Requires Visual Studio 2022 or 2026 with the **Desktop development with C++** workload.

```powershell
git clone --recursive https://github.com/umbriel-audio/umbriel-bass.git
cd umbriel-bass
./build.ps1 -Gates   # builds plugin, standalone and tests, then runs the tests in Release and Debug
```

Outputs land in `build/release/UmbrielBass_artefacts/Release/`. See [CONTRIBUTING.md](CONTRIBUTING.md) for more.

## Engineering notes

Real-time audio code fails in ways that are hard to hear in a quick test, so correctness is enforced with
automated tests and validators:

- **No allocations on the audio thread.** A custom allocation tracker hooks the C runtime heap in Debug builds, so
  even allocations inside the maths library (Eigen) are caught. On Linux, RealtimeSanitizer checks the whole suite.
- **The shipped binary is tested, not just the code.** Tests host the built `Umbriel Bass.vst3` and
  `Umbriel Bass.clap` the way a DAW does, restore a session with an A2 capture and compare the audio with the
  in-process processor. pluginval (strictness 10) and [clap-validator](https://github.com/free-audio/clap-validator)
  run against the release binaries.
- **Lock-free, crossfaded model swaps.** Captures are loaded and prepared off the audio thread and swapped in by
  pointer; the audio thread never waits.
- **Truthful latency.** The reported delay matches the measured delay within ±1 sample at five host rates and five
  block sizes.
- **Mutation-checked regression tests.** Key tests were verified by reintroducing the bug and watching them fail.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the signal flow, threads and code layout.

## Contributing

Bug reports, sound feedback and pull requests are welcome: start with [CONTRIBUTING.md](CONTRIBUTING.md) and the
[good first issues](docs/good-first-issues.md). Tried Umbriel Bass in a DAW? [docs/HOSTS.md](docs/HOSTS.md) says how to
report it. Report security problems privately (see [SECURITY.md](SECURITY.md)). Everyone taking part follows the
[Code of Conduct](CODE_OF_CONDUCT.md).

## Credits and license

- [NeuralAmpModelerCore](https://github.com/sdatkinson/NeuralAmpModelerCore) by Steven Atkinson and contributors
  (MIT), including the A2 architecture developed with TONE3000.
- [JUCE](https://juce.com) (AGPLv3 / commercial).
- Eigen (MPL2), nlohmann/json (MIT), and AudioDSPTools (MIT) via NAM Core.
- Captures belong to their creators and come with their own terms. Umbriel Bass doesn't bundle any.

Versions, licences and copyright holders of everything bundled are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This project is licensed under the **GNU AGPL v3 or (at your option) any later version** (AGPL-3.0-or-later). See
[LICENSE](LICENSE).
