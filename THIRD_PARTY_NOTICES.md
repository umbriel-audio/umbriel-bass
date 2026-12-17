# Third-party notices

Umbriel Bass is licensed under the GNU AGPL v3 or later (AGPL-3.0-or-later; see [LICENSE](LICENSE)). It is built from, and its binaries
contain, the third-party components below. Each entry was checked against the licence file or header in that
component's own source tree at the version we build (paths are relative to the repo root; JUCE's paths are
relative to its FetchContent checkout, `build/<config>/_deps/juce-src`).

Update this file in the same change that adds, removes or upgrades a dependency.

<!-- REUSE-IgnoreStart -->

## Linked into the plugin, standalone and tests

| Component | Version | Licence (SPDX) | Copyright | Licence text |
|---|---|---|---|---|
| [NeuralAmpModelerCore](https://github.com/sdatkinson/NeuralAmpModelerCore) | v0.6.0 (`0b3d3c9`) | MIT | (c) 2023 Steven Atkinson | `third_party/NeuralAmpModelerCore/LICENSE` |
| [Eigen](https://gitlab.com/libeigen/eigen) (via NAM Core, `Dependencies/eigen`) | 5.0.1 (`bc3b398`) | MPL-2.0 (a few files BSD-3-Clause, Apache-2.0 or MINPACK; see note) | Eigen authors (per file) | `third_party/NeuralAmpModelerCore/Dependencies/eigen/COPYING.README`, `COPYING.MPL2` |
| [nlohmann/json](https://github.com/nlohmann/json) (via NAM Core, `Dependencies/nlohmann/json.hpp`) | 3.12.0 | MIT | (c) 2013-2025 Niels Lohmann | header of `json.hpp` |
| [AudioDSPTools](https://github.com/sdatkinson/AudioDSPTools) (via NAM Core) | v0.1.1 (`0827c6c`) | MIT | (c) 2023 Steven Atkinson | `third_party/NeuralAmpModelerCore/Dependencies/AudioDSPTools/LICENSE` |
| Lanczos resampler: `LanczosResampler.h` (in AudioDSPTools, `dsp/ResamplingContainer/Dependencies/`, modified by S. Atkinson); the only AudioDSPTools file we compile | from iPlug2 `40ebb56` | Zlib (the iPlug 2 licence); its sst-basic-blocks origin is GPL-3.0-or-later with a file-specific MIT/BSD permission (see note) | (c) the iPlug 2 Developers, based on WDL-OL/iPlug by Oli Larkin and iPlug v1 by John Schwartz / Cockos; sst-basic-blocks: Copyright 2023, various authors, this file by Paul Walker (baconpaul) | both notices copied into the file's header |
| [JUCE](https://juce.com) modules | 9.0.3, patched by `tools/patches/juce.cmake` (one fix for a memory leak in its Windows accessibility events, marked `UMBRIEL_PATCHED`) | AGPL-3.0-only (JUCE's dual licence: AGPLv3 or the commercial JUCE 9 licence; its `LICENSE.md` names "AGPLv3" without "or later", and its `JUCE.spdx.json` declares `AGPL-3.0-only OR LicenseRef-JUCE-Commercial`) | (c) Raw Material Software Limited | `LICENSE.md` |
| [TONE3000 plugin](https://github.com/tone-3000/tone3000-plugin): `TunerDetector` (YIN pitch detector), adapted into `Source/analysis/Tuner.{h,cpp}` | commit `ab5e5ae` (2026-10-06) | MIT | (c) 2026 TONE3000 | MIT notice copied into the header of `Source/analysis/Tuner.h` (upstream `LICENSE`) |

### Inside JUCE, compiled into our Windows binaries

JUCE bundles these in the modules we use (`juce_audio_utils` and its dependencies, built with `JUCE_WEB_BROWSER=0`,
`JUCE_USE_CURL=0` and JUCE's default codec and image-format options). JUCE 9 inventories its bundled code in
`JUCE.spdx.json`; we checked that list, and each row below, against the files in the checkout. Versions are from
each component's own headers, or from JUCE's `JUCE_UPSTREAM.txt` where the headers carry none (marked †). The
linker can drop unused code from a given binary (it drops ASIO from the VST3, for example); this list is
everything that is compiled, which is the conservative set.

| Component | Version | Licence (SPDX) | Copyright | Licence text (under `modules/`) |
|---|---|---|---|---|
| Steinberg VST3 SDK | 3.8.0 (`kVstVersionString` "VST 3.8.0") | MIT (the SDK's `LICENSE.txt` is now the MIT License; earlier SDKs were dual Steinberg/GPLv3) | (c) 2025, Steinberg Media Technologies GmbH | `juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt` (same text in its `base/`, `pluginterfaces/`, `public.sdk/`) |
| sheredom json.h (inside the VST3 SDK, used by its moduleinfo parser) | not stated | Unlicense (public-domain dedication) | none claimed (public domain) | header of `juce_audio_processors_headless/format_types/VST3_SDK/public.sdk/source/vst/moduleinfo/json.h` |
| PreSonus pslextensions (`ipslviewembedding.h`, via the VST3 headers) | not stated | Public domain (per its header) | PreSonus Software Ltd. | header of `juce_audio_processors_headless/format_types/pslextensions/ipslviewembedding.h` |
| zlib | 1.3.2 | Zlib | (C) 1995-2026 Jean-loup Gailly and Mark Adler | `juce_core/zip/zlib/LICENSE` (version from `zlib.h`) |
| libFLAC | 1.5.0 | BSD-3-Clause | (C) 2000-2009 Josh Coalson, (C) 2011-2023 Xiph.Org Foundation | `juce_audio_formats/codecs/flac/Flac Licence.txt` (version from `juce_flac_config.h`) |
| libogg | 1.3.6 † | BSD-3-Clause | (c) 2002-2020 Xiph.org Foundation | `juce_audio_formats/codecs/ogg/COPYING` |
| libvorbis | 1.3.7 | BSD-3-Clause (`lib/lpc.c` also carries a preserved Degener/Bormann notice; see note) | (c) 2002-2020 Xiph.org Foundation | `juce_audio_formats/codecs/vorbis/COPYING` (version from `lib/info.c`) |
| Opus | 1.6.1 | BSD-3-Clause, plus royalty-free patent licences (see note) | 2001-2023 Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon | `juce_audio_formats/codecs/opus/opus/COPYING`, `LICENSE_PLEASE_READ.txt` |
| opusfile | 0.12-59-g6dfd29e † | BSD-3-Clause | (c) 1994-2013 Xiph.Org Foundation and contributors | `juce_audio_formats/codecs/opus/opusfile/COPYING` |
| libopusenc | 0.3 | BSD-3-Clause (a few files BSD-2-Clause-style or a preserved Degener/Bormann notice; see note) | (c) 1994-2013 Xiph.Org Foundation and contributors, (c) 2017 Jean-Marc Valin, and others per file | `juce_audio_formats/codecs/opus/libopusenc/COPYING` |
| libpng | 1.6.58 | libpng-2.0 | (c) 1995-2026 The PNG Reference Library Authors, (c) 2018-2026 Cosmin Truta, and others listed | `juce_graphics/image_formats/pnglib/LICENSE` |
| IJG libjpeg | release 10 of 25-Jan-2026 (`JPEG_LIB_VERSION` 100 in `jpeglib.h`; JUCE no longer ships `jversion.h`) | IJG | (C) 1991-2026 Thomas G. Lane, Guido Vollbeding | `juce_graphics/image_formats/jpglib/README` ("LEGAL ISSUES"; see note) |
| libwebp (including sharpyuv) | 1.6.0 | BSD-3-Clause, plus Google's WebM patent grant | (c) 2010 Google Inc. (authors listed in `AUTHORS`) | `juce_graphics/image_formats/libwebp/COPYING`, `PATENTS` |
| HarfBuzz | 14.2.1 | MIT-Modern-Variant ("Old MIT") | (c) 2010-2022 Google, Inc., and others listed | `juce_graphics/fonts/harfbuzz/COPYING` |
| SheenBidi | 2.9.0 | Apache-2.0 | (C) 2014-2025 Muhammad Tayyab Akram (per file) | `juce_graphics/unicode/sheenbidi/LICENSE` |
| LunaSVG | 3.5.0 | MIT | (c) 2020-2025 Samuel Ugochukwu | `juce_graphics/drawables/lunasvg/LICENSE` |
| PlutoVG (bundled with LunaSVG; symbols renamed by JUCE) | 1.3.2 | MIT | (c) 2020-2025 Samuel Ugochukwu | `juce_graphics/drawables/lunasvg/plutovg/LICENSE` |

JUCE's `JUCE.spdx.json` also lists AudioUnitSDK, the AAX SDK, Oboe, the OpenGL registry headers, CHOC/QuickJS,
the LV2 SDK (lv2, lilv, serd, sord, sratom), Box2D, Chromium's `cubic_bezier` (`juce_animation`) and the
`@juce-framework/webview` TypeScript package. They belong to modules, platforms or options we don't build
(macOS, AAX, Android, OpenGL, JavaScript, LV2 hosting, Box2D, `juce_animation`, `JUCE_WEB_BROWSER`), so they are
not in our binaries. Nor is the Karla test font in `juce_TypefaceTestData.cpp`, which is compiled only with
`JUCE_UNIT_TESTS`. Add them here if that changes.

### Audio driver SDKs

| Component | Version | Licence (SPDX) | Copyright | Licence text (under `modules/`) |
|---|---|---|---|---|
| Steinberg ASIO SDK headers (`asio.h`, `asiosys.h`, `iasiodrv.h`); Windows only, `JUCE_ASIO=1` | 2.3 (per `asio.h` / `iasiodrv.h`) | LicenseRef-Steinberg-ASIO OR GPL-3.0-only (dual; we use it under GPL-3.0, see note) | (c) 2025, Steinberg Media Technologies GmbH | `juce_audio_devices/native/asio/LICENSE.txt` |

The ASIO code is compiled into the Windows Standalone and the test binary. It is compiled into the shared JUCE
code but the linker drops it from the VST3: the ASIO-specific string "ASIO DirectX Full Duplex" (from
`juce_ASIO_windows.cpp`) is present in the Release Standalone and absent from the Release VST3.

### CLAP format, compiled into the CLAP binary

JUCE 9.0.3 has no CLAP format, so the CLAP (`Umbriel Bass.clap`) is built with clap-juce-extensions, which CMake
fetches into `build/<config>/_deps/clap_juce_extensions-src` with its two submodules (paths below are relative to
that checkout). Only the CLAP wrapper uses them; CMake also puts the small `clap_juce_extensions` static library
on the shared plugin code's link line, so the linker may pull it into the other formats only where referenced.
We modify one file, `src/wrapper/clap-juce-wrapper.cpp`, at configure time with
`tools/patches/clap-juce-extensions.cmake` (two CLAP spec fixes, marked `UMBRIEL_PATCHED`; MIT permits
modification).

| Component | Version | Licence (SPDX) | Copyright | Licence text |
|---|---|---|---|---|
| [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions) | `7adee3a` on main, patched (its last release tag, 0.26.0 from 2022, predates JUCE 9 support) | MIT | (c) 2019-2020 Paul Walker | `LICENSE.md` |
| [CLAP](https://github.com/free-audio/clap) headers (`clap-libs/clap`) | 1.2.7 (`29ffcc2`) | MIT | (c) 2021 Alexandre BIQUE | `clap-libs/clap/LICENSE` |
| [clap-helpers](https://github.com/free-audio/clap-helpers) (`clap-libs/clap-helpers`) | `a61bcdf` | MIT | (c) 2021 Alexandre BIQUE | `clap-libs/clap-helpers/LICENSE` |

The test binary also includes the CLAP headers, to host the built CLAP. Not bundled: the CI downloads
[clap-validator](https://github.com/free-audio/clap-validator) 0.4.1 (MIT) to validate the CLAP; it is not part
of any release.

### Loaded at run time on Linux, not bundled

Linux builds (no Linux release yet) compile JUCE with `JUCE_USE_CURL=1` and `JUCE_LOAD_CURL_SYMBOLS_LAZILY=1`, so
TONE3000's HTTPS uses the system's libcurl (curl licence, (c) Daniel Stenberg and contributors), opened with `dlopen`
on the first request. Only its headers are used at build time; nothing links against it or ships it. Windows and
macOS builds keep `JUCE_USE_CURL=0`.

### Windows installer

The `UmbrielBass-<version>-windows-x64-setup.exe` installer is built with [Inno Setup](https://jrsoftware.org/isinfo.php)
6 (Inno Setup License, a permissive licence: (C) 1997-2026 Jordan Russell, portions (C) 2000-2026 Martijn Laan), whose
setup and uninstaller runtime is inside the installer; its own copyright notices and web address stay in place. Inno
Setup is a build tool, not part of the plugin or the app.

### In the repository, not in the binaries

- `CODE_OF_CONDUCT.md` is the [Contributor Covenant](https://www.contributor-covenant.org) 2.1 (CC-BY-4.0; licence
  text in `LICENSES/CC-BY-4.0.txt`), unchanged apart from the enforcement contact.
- The website (`site/`) bundles a Latin subset of the [Jost](https://github.com/indestructible-type/Jost) typeface
  (`site/fonts/Jost-latin.woff2`; OFL-1.1, Copyright 2020 The Jost Project Authors; licence text beside it in
  `site/fonts/OFL.txt` and in `LICENSES/OFL-1.1.txt`). The plugin and the app don't contain it.

## Notes

- **Eigen:** we don't define `EIGEN_MPL2_ONLY`, so the few non-MPL files Eigen lists in `COPYING.README` may be
  compiled in. MPL-2.0 is file-level copyleft: the Eigen sources we use are unmodified and published in the
  submodule.
- **NAM Core's other copies:** AudioDSPTools has its own `Dependencies/eigen` and `Dependencies/nlohmann`
  submodules. We don't put them on the include path; the copies above are the ones compiled.
- **Lanczos resampler:** `Source/IPlugResampler.h` includes only
  `ResamplingContainer/Dependencies/LanczosResampler.h`; `Source/RealtimeResampler.h` replaces AudioDSPTools'
  `ResamplingContainer.h`, which we no longer compile. The file's header carries two notices. (a) It came from
  iPlug2 (`40ebb56`) under the iPlug 2 licence (Zlib terms) and was modified by Steven Atkinson. (b) It is
  derived from Surge Synth Team's sst-basic-blocks `LanczosResampler.h`, which is GPL-3.0-or-later, with a note
  that this file alone (sole author Paul Walker) "can be used in an MIT/BSD context as well as a GPL3 context, by
  copying it and modifying it as you see fit", the exception applying only to that file. Either way the terms
  are compatible with distributing the combined work under AGPLv3 (GPLv3 §13 / AGPLv3 §13). The file has no
  `#include` of WDL (only standard headers, plus `simde`/`emmintrin.h` when `AUDIODSPTOOLS_SIMDE` is defined,
  which we don't), so the Cockos WDL headers (`heapbuf.h`, `ptrlist.h`, `wdltypes.h`), reached only through
  `ResamplingContainer.h`, are no longer compiled.
- **ASIO:** the SDK's `LICENSE.txt` offers the proprietary Steinberg ASIO License "or alternatively ... the
  General Public License (GPL) Version 3". We take the GPLv3 option (the proprietary option needs a signed
  agreement with Steinberg and forbids redistributing the SDK). GPLv3 §13 and AGPLv3 §13 allow combining GPLv3
  and AGPLv3 code in one binary, each part keeping its own licence.
- **IJG:** as its licence requires for executable distributions: this software is based in part on the work of
  the Independent JPEG Group.
- **Patents:** Opus's `COPYING` and `LICENSE_PLEASE_READ.txt` point to royalty-free IETF patent licences (Xiph.Org,
  Microsoft, Skype, Broadcom); libwebp ships Google's WebM patent grant in `PATENTS`.
- **Degener/Bormann notice:** libvorbis `lib/lpc.c` and libopusenc `src/opusenc.c` contain LPC code derived from
  Jutta Degener and Carsten Bormann (Technische Universität Berlin), with their permissive notice preserved:
  "Any use of this software is permitted provided that this notice is not removed". libopusenc's `resample.c`
  (3-clause, Jean-Marc Valin / Thorvald Natvig) and `unicode_support.c` (2-clause, LoRd_MuldeR) carry their own
  BSD-style headers.
- **Not bundled:** the CI downloads [pluginval](https://github.com/Tracktion/pluginval) (GPL-3.0) to validate the
  plugin; it is not part of any release. The tests read NAM Core's `example_models/` from the submodule; release
  builds don't ship them.
- **UI spike only (never shipped):** the `UmbrielUiSpike` plugin and `UmbrielUiSpikeTests` (Windows) statically link
  Microsoft's WebView2 SDK loader, NuGet package `Microsoft.Web.WebView2` 1.0.3485.44 (BSD-3-Clause, (C) Microsoft
  Corporation; `LICENSE.txt` in the package, which CMake downloads into `build/<config>/_deps/webview2`), build JUCE
  with `JUCE_WEB_BROWSER=1`, and embed JUCE's `@juce-framework/webview` bridge module (`index.js`, JUCE's dual
  licence). None of it is in the Umbriel Bass binaries.

<!-- REUSE-IgnoreEnd -->
