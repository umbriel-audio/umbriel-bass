# Feature registry

One file per user-facing feature: what it does, why it's built that way, and the proof. It feeds user docs,
release notes and announcements, so it's written for players first and kept short.
**Closeout rule:** a feature isn't done until its file (changed sections, a dated changelog line with the commit
hash, status, last-verified) and its line below are updated. New files start from [TEMPLATE.md](TEMPLATE.md).
Status: **shipped** (in the build and reachable) · **building** (in progress, or built and tested but not yet wired into
the plugin) · **planned** (1.0 scope, no file yet).
For a walkthrough of the editor as a player sees it, read the [user guide](../user-guide.md) (with screenshots from
[docs/images](../images/README.md)); it links back here, so when a control's name or behaviour changes, update both,
and refresh the screenshots when a page's layout changes.

## Rig

- [Amp and cab](amp-and-cab.md) — load a NAM capture and a cab IR; A2 Full/Lite; click-free swaps; level matching; damaged files rejected with a plain reason — shipped
- [Split amp](split-amp.md) — clean low band under any capture: crossover, Low Glue, Grunt/Attack, Drive, cab placement, Fizz; Modes (Split / Blend / Amp / DI), Blend and Level lock, auto phase-match; the hero display (draggable Split line, band level handles, sum health, Solo Clean / Solo Amp / X-ray) — building
- Phase alignment — measures the capture on load and lines up the clean and amp bands so they add without a notch; Phase chip, manual Polarity / Rotate / Fine delay; part of the [split amp](split-amp.md); wired in, listening sign-off pending — building
- Cab placement — cab on the high band only or on the whole rig; part of the [split amp](split-amp.md) — building
- [Rigs](rigs.md) — whole sounds saved under a name: header `<` `>` / Save / rig browser, gapless level-consistent switching, a DI starter plus seven DSP-only starter rigs, your own rigs on disk; references captures, never bundles them; starter rigs await listening sign-off — building
- [TONE3000 browse](tone3000.md) — optional: a TONE3000 button on the capture slot (splash, sign-in and pick in the browser, model choice, download), the loaded tone's title and creator, "Download again" / "Find a replacement" for a project's missing TONE3000 capture, sign in/out and cache clearing in Settings; never embedded in sessions; HTTPS on Linux through lazily loaded libcurl; real-account trial and official logo assets pending — building

## Dynamics

- [Comp](comp.md) — a bass compressor before the amp (Smooth/Punch/Clean), off in a fresh instance — shipped
- Low Glue — a glue compressor on the split's clean low band; in the [split amp](split-amp.md) — building
- [Gate and tuner](gate-and-tuner.md) — noise gate that closes the whole sound together (Translate included), without chatter on low notes; tuner down to drop A, with mute — shipped
- [Output limiter and safety](output-limiter.md) — zero-latency limiter at -1 dBFS (on by default), NaN guard with capture reset, sub filter, Safe DI, True DI — shipped

## Tone

- [Bass EQ](bass-eq.md) — post-amp, preamp-style 4-band EQ (Bass, Low-mid, High-mid, Treble); live spectrum of its output behind the curve — shipped
- Grunt / Attack — low and high shelves into the amp capture; in the [split amp](split-amp.md) — building
- [Translate](translate.md) — harmonics that make the low end audible on small speakers, with a never-saved phone preview and an "audible on phone" reading; wired in (Translate chip and page, hold-to-listen Phone preview), listening sign-off pending — building
- [Envelope filter](envelope-filter.md) — 4 Sounds (Funk, Growl, Tuba, Subtle), Sweep relative to your loudest note; wired in after the Comp, before the split (Env filter chip and page with live response and cutoff graphs), all 16 §7 tests but auto level in, Detector low cut 60 Hz by default (every string sweeps alike), listening sign-off pending — building

## Setup

- [Calibration and bass profiles](calibration.md) — "play your loudest note" once per bass, so Comp Amount, Low Glue and Drive mean the same on every bass; a Calibrate dialog and a Bass profile picker in the header; profiles kept per computer, outside rigs and sessions — shipped
- [First-run setup](first-run.md) — "Bass-ready" in five steps on a computer's first open: bass type and name, input trim, calibration, a starting rig; Skip setup changes nothing; Settings > Set up Umbriel... runs it again — building

## Platform

- [Editor](editor.md) — the N3 editor: header with the Umbriel Bass mark, the window (sonar low-end view and tuner), the chain row (stations, effect chips, mirrors of the daily controls) and one page per station (every parameter's home, MORE folds, graphs, EQ curve editor, hold-to-listen Phone preview), footer with live CPU and latency; N3 look (black anodised + glass, moon knobs, machined keys, clean band teal, amp band ivory; 1440 x 900 at 75-150 %; dark default, light as a Settings option); a Dev panel with every parameter one click away; keyboard and screen-reader accessible, theme and size remembered, slot cards with Locate…, Reconnect and Use this file; walked through in the user guide with screenshots; the open station's tab is one shape with its page and the Amp + Cab lanes follow what plays (visual pass 2026-12-15, Peter's look done) — building
- [Formats, CPU and ASIO](formats-and-platform.md) — VST3, CLAP and standalone on Windows, ASIO, AVX2 requirement, CPU cost; an unsigned installer (which stops on a CPU without AVX2) and a zip on GitHub Releases (user data kept on uninstall) — shipped
- [Standalone practice rig](standalone.md) — remembers your interface (with a notice if it's missing), an input picker with a "no signal" hint, autosave and crash recovery, one-click Safe DI, True DI and Tuner Mute — shipped
- DSP block library — internal building blocks (crossover, filters, limiter) for the features above; not user-facing — building
- UI technology spike — a separate, never-shipped test plugin comparing a WebView editor with a native one; not user-facing; results in [ui-spike-results.md](../ui-spike-results.md) — building

## Trust

- [Latency and sample rates](latency-and-sample-rates.md) — truthful latency, fixed 48 kHz engine, no aliasing at high host rates — shipped
- [Session recall](session-recall.md) — sessions reopen exactly; a local model store finds moved files; missing files keep their reference and the editor offers Locate… and Reconnect; opt-in embedding of your own files — shipped
- [Real-time safety](realtime-safety.md) — no dropouts from memory or locking on the audio thread, proven in CI — shipped
