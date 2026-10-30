# UI technology spike (N17): results

Decision D1 picks the plugin's UI technology: a JUCE WebView editor (HTML/CSS/JS) or a native JUCE editor driven by
design tokens. This spike built both behind one switch and measured them against the six pass criteria. It is a
separate plugin, **Umbriel UI Spike** (manufacturer `Umbr`, plugin `UmbS`, bundle `com.umbrielaudio.umbriel-ui-spike`,
VST3 + Standalone, Windows only). It is never shipped: CI uploads only the Umbriel Bass binaries, and nothing in the
shipped targets, `PluginProcessor` or `PluginEditor` changed.

**Status (2026-10-23): criteria 2, 4 and 5 pass, criterion 3 fails for the web editor, and criteria 1 and 6 are
partly pending on Peter's DAW checks (checklist below).** Under the decision rule ("if any of 1, 3 or 5 fails, choose
native"), the numbers so far point to **native**. Re-measure criterion 3 on a quiet machine before deciding: these
runs shared the CPU with other builds (see "Conditions").

## What was built

| | Web editor (option a) | Native editor (option b) |
|---|---|---|
| Controls | 3 rotaries (Drive, Tone, Level), Bright toggle, Voicing choice | same, as JUCE `Slider`/`ToggleButton`/`ComboBox` |
| Binding | `WebSliderRelay`/`WebToggleButtonRelay`/`WebComboBoxRelay` + `Web*ParameterAttachment`, drag gestures via `sliderDragStarted/Ended` | `AudioProcessorValueTreeState` attachments |
| Styling | CSS custom properties; `/theme.css` is generated from the C++ token table | `TokenLookAndFeel` reads the same token table |
| Assets | `index.html`, `app.js`, `app.css` embedded with `juce_add_binary_data` and served by a resource provider. JUCE's bridge (`@juce-framework/webview` `dist/index.js`, a prebuilt ES module) is served straight from the pinned JUCE tree. No npm step. | none |
| Meter + "sonar-lite" | 30 fps timer drains the FIFO, runs a 2048-point FFT into 64 log bands (30 Hz to 8 kHz) and emits one event per frame; a canvas scrolls one column per frame | same analysis; a software `Image` scrolls one column per frame |

Both editors share the audio side: `processBlock` pushes into `SonarFeed`, a fixed-size `juce::AbstractFifo` that
never allocates, locks or waits and drops (and counts) samples when no editor drains it. The editor header switches
Web/Native at runtime; the choice is saved with the session. The palette (warm stone `#d7cfc0`, brass `#b08d57`) exists
only as tokens.

Code: `Source/spike/` (`SonarFeed.h`, `SonarAnalyser.h`, `SpikeTokens.h`, `SpikeProcessor`, `SpikeEditor`,
`NativePanel`, `WebPanel`, `web/`). Tests: `Tests/UiSpikeFeedTests.cpp` (in `UmbrielBassTests`, all platforms, RTSan
on Linux CI) and `Tests/UiSpikeTests.cpp` (the `UmbrielUiSpikeTests` host, Windows).

## What JUCE 9.0.3 needs for WebView2 (checked against its headers and CMake)

- `JUCE_WEB_BROWSER=1` and `JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1` (which also sets `JUCE_USE_WIN_WEBVIEW2`),
  plus `Options::Backend::webview2` on every `WebBrowserComponent`. Without the backend option JUCE uses the legacy
  IE engine.
- The **WebView2 SDK** (`WebView2.h`, `WebView2EnvironmentOptions.h`, `WebView2LoaderStatic.lib`). It ships only as
  the NuGet package `Microsoft.Web.WebView2`; JUCE's `FindWebView2.cmake` expects it in the user's NuGet folder. We
  pin **1.0.3485.44** (the version JUCE's find script recommends), and CMake downloads it from nuget.org at configure
  time, checks its SHA-256 (`bc09150b179246ac90189649b13be8e6b11b3ac200e817e18df106e1f3cf489e`) and extracts it to
  `build/<config>/_deps/webview2`. BSD-3-Clause. With static linking, no `WebView2Loader.dll` has to ship next to the
  plugin.
- The **WebView2 Runtime** (Evergreen) on the user's machine. It's preinstalled on Windows 11 and current Windows 10.
- A **writable user-data folder**. The default is next to the host's `.exe` (often read-only under Program Files), so
  the spike uses `%LOCALAPPDATA%\Umbriel Audio\Umbriel UI Spike\WebView2`.
- On this machine everything worked: no SDK install, no reboot, no Visual Studio component needed.

## Measurements

`./build.ps1 -Spike` reproduces these numbers (`UmbrielUiSpikeTests --measure`). CPU and memory are summed over the
test-host process **and all its child processes**: WebView2 runs in `msedgewebview2.exe` children (browser, GPU,
renderer), so a per-process number would hide most of its cost. CPU is % of one core. Two full runs, plus the
Direct2D comparison (`UMBRIEL_SPIKE_RENDERER=direct2d`):

| Measure | Web | Native (software renderer) | Native (Direct2D, JUCE's default) |
|---|---|---|---|
| Editor open, cold (first in process) | 342 ms / 500 ms | 9 ms / 12 ms | |
| Editor open, warm median (p95) | 137 ms (215) / 114 ms (207) | 10 ms (25) / 11 ms (15) | |
| Warm worst case in 500 opens | 5149 ms (one outlier) | | |
| CPU, editor open, idle (sonar scrolling silence) | 17.4% (9.0% with Direct2D header) | 5.0% | 98.3% |
| CPU, sonar running on a 41 Hz pluck | 19.8% (17.4%) | 6.8% | 95.7% |
| Sonar frames drawn per second (target 30) | 29.7 | 29.3 to 29.7 | 7.0 to 7.7 |
| Memory, 1 instance (process tree, private) | +162 MB | +1.2 MB | |
| Memory, 8 instances | +366 MB (14 processes) | +11.4 MB | |
| 500 open/close cycles | no crash; +2.2 MB; WebView2 processes gone 0.3 s after the last close; USER handles 10 -> 11, GDI flat | no crash; -1.0 MB | |
| Host scale 125% / 150% | WebView2 window 900x500 / 1080x600 for a 720x400 panel (correct) | correct | |
| WebView2 runtime missing | readable native message + Native still reachable | n/a | |

"Open" is from editor construction to the page reporting its first painted frame (web) or the first paint (native).
The gate run of the same tests (60 web cycles) measured cold 500 to 750 ms and warm medians 110 to 213 ms.

### Conditions

Windows 11 (build 26200), 32 logical cores, NVIDIA RTX 5080 driving one 1920x1080 60 Hz display at 100% scaling, plus
an AMD integrated GPU with no display. Other agents' builds ran in parallel during every run (overall CPU load up to
100%, two `link.exe` processes at about 4 cores each), so the CPU and timing numbers are noisy upper bounds. One
loaded run measured a 490 ms warm-open median.

## Against the pass criteria

| # | Criterion | Web | Native |
|---|---|---|---|
| 1 | Six DAWs: automation with gestures, state reload, 10 open/close | **pending** (checklist) | **pending** |
| 2 | Open ≤ 400 ms warm, ≤ 1.5 s cold | pass (median), but one 5.1 s warm outlier in 500 | pass |
| 3 | CPU ≤ 2% idle, ≤ 5% with sonar | **fail** (9 to 17% idle, 17 to 20% sonar) | **fail as measured** (5.0% / 6.8%), close; Direct2D far worse |
| 4 | 8 instances add ≤ 400 MB | pass, narrowly (+366 MB) | pass (+11 MB) |
| 5 | 500x open/close, no crash or leak | pass | pass |
| 6 | 125/150% scaling, keyboard + NVDA, fallback without runtime | host scaling pass (after a workaround), fallback pass; OS DPI scaling and NVDA **pending** | host scaling pass; OS DPI and NVDA **pending** |

Criterion 3 for both editors includes the spectrogram scrolling at 30 fps even on silence. Pausing the sonar when the
input is silent would bring "idle" near zero for both; it wasn't built here, so the numbers above are what the spike
does, not a best case.

## Findings worth keeping, whichever option wins

1. **JUCE 9's Direct2D renderer cost a whole core.** The native editor at 30 fps used 96 to 98% of a core and drew
   only 7 to 8 frames per second with JUCE's default Direct2D renderer; with JUCE's software renderer the same editor
   used 5 to 7% at 30 fps. The spike editor therefore selects the software renderer for its window
   (`SpikeEditor::preferredRenderer`). Not yet explained: it may be specific to this two-GPU machine. Re-check on a
   single-GPU machine before relying on Direct2D in Umbriel Bass.
2. **Host scaling doesn't reach WebView2 on its own.** A host scale change (`AudioProcessorEditor::setScaleFactor`, as
   VST3 and CLAP hosts call on HiDPI displays) is a transform on an ancestor. No component bounds change, so JUCE never
   resizes the native WebView2 window, and the page stayed at 720x400 px inside a 900x500 editor. The spike re-sends
   the browser bounds after a scale change (`WebPanel::refreshNativeBounds`); the "Host scale" tests fail without it.
3. **A missing WebView2 runtime fails silently in JUCE.** If the WebView2 environment can't be created, JUCE falls back
   to the legacy IE engine, which can't run ES modules: a blank or broken page. The spike checks the runtime first
   with the loader's `GetAvailableCoreWebView2BrowserVersionString` (synchronous; `areOptionsSupported` creates a whole
   environment per call) and shows a readable native message with an install link and the Native switch instead.
4. **WebView2's memory is mostly fixed cost.** The first view costs about 160 MB (browser, GPU and renderer processes);
   each further view about 29 MB, because instances with the same user-data folder share one browser process. Its
   processes exit asynchronously, 0.3 s after the last view closes.
5. **Rare slow opens.** One warm web open in 500 took 5.1 s; the rest were under 0.8 s.

## Gate impact

Since D1 was decided (native JUCE), the spike is no longer part of `./build.ps1 -Gates` (2026-10-30): on GitHub's
Windows runner its targets cost about 10 minutes of every run. `./build.ps1 -Spike` still builds it and runs its test
host (60 web and 500 native open/close cycles, sonar, fallback, scaling, state) with measurements; locally that host
runs in about 38 s. `-DUMBRIEL_UI_SPIKE=OFF` drops it from the build entirely. Linux builds skip the spike (the WebView
editor would need WebKitGTK); its FIFO test is part of the main test suite and still runs everywhere, including under
ASan/UBSan and RTSan.

## Maintainer checklist: criterion 1 (and the rest of 6)

Build with `./build.ps1`; the plugin is `build/release/UmbrielUiSpike_artefacts/Release/VST3/Umbriel UI Spike.vst3`.
Copy it to `C:\Program Files\Common Files\VST3` and rescan. Test in **Reaper, Ableton Live 12, FL Studio, Cubase,
Studio One and Bitwig**. In each DAW, run the whole list once with the editor on **Web** and once on **Native** (header
buttons, top right):

1. Insert the plugin on an audio track with a bass DI and play. The meter moves, and the sonar scrolls smoothly with
   the low notes visible near the bottom.
2. Arm automation for Drive. Drag the Drive knob for 2 to 3 seconds and release. The DAW records one smooth
   automation pass (a single undo step where the DAW shows one).
3. Play back. The knob follows the automation, both with the editor open and after reopening it.
4. Draw automation for Bright (toggle) and Voicing (choice) in the DAW. The toggle and the choice box follow on
   playback.
5. Set non-default values, save the project, close the DAW, reopen it. Values and the Web/Native choice come back.
6. Close and reopen the editor 10 times, quickly. No crash, no blank or white window, no stuck old window.
7. Resize the editor from its corner (Web and Native). The layout follows and nothing is cut off.
8. FL Studio and Ableton: also move the plugin window between monitors, if you have two.
9. Windows display scaling at 125% and 150% (Settings > Display > Scale; sign out if Windows asks): reopen the editor.
   Text is sharp, nothing is cut off, and the web page fills the window.
10. Keyboard: click into the editor, press Tab to move between controls, use the arrow keys on a knob. In NVDA, each
    knob reads its name and value (for example "Drive, 3.00").
11. Note anything odd, and the DAW version, in the issue or PR. Task Manager (Details tab, with the "CPU" and "Memory"
    columns, including the `msedgewebview2.exe` processes) gives a rough CPU and memory check per DAW.

Optional, criterion 6 fallback: on a machine without the WebView2 runtime (or a VM), the Web view shows a readable
"needs the Microsoft Edge WebView2 Runtime" message and the Native button still works.

## Deferred

- macOS and Linux (WKWebView, WebKitGTK) are untested.
- Headless screenshot tests of the web UI against a mock bridge, and the CSS-variable skin loader.
- Pausing the sonar on silence (criterion 3 "idle").
- NVDA, OS DPI scaling and the six-DAW matrix need Peter (above).
