# Host compatibility

Which hosts Umbriel Bass has been tried in, and how. Windows x64 only for now.

## What is verified automatically

These run against the release binaries before a release. They test the plugin the way a host uses it, but they are
not DAWs.

| Check | Format | What it proves |
|---|---|---|
| [pluginval](https://github.com/Tracktion/pluginval) 1.0.4 at strictness 10 (the strictest level) | VST3 | Loads, scans, opens and closes the editor, processes audio at many sample rates and block sizes, saves and restores state, and survives parameter fuzzing |
| [clap-validator](https://github.com/free-audio/clap-validator) 0.4.1 | CLAP | CLAP conformance tests: none fail (a few don't apply and are skipped) |
| "Shipped VST3" test | VST3 | Hosts the built `Umbriel Bass.vst3` through JUCE's plugin hosting, restores a session with an A2 capture and checks the audio matches the in-process plugin |
| "Shipped CLAP" test | CLAP | The same for `Umbriel Bass.clap`, through a minimal CLAP host |
| Standalone tests | Standalone | The shipped app contains JUCE's ASIO backend; remembering the audio device, autosave and crash recovery |

## DAWs

| Host | VST3 | CLAP | Notes |
|---|---|---|---|
| REAPER | not yet tested | not yet tested | |
| Ableton Live | not yet tested | not yet tested | |
| Cubase | not yet tested | not yet tested | |
| Studio One | not yet tested | not yet tested | |
| Bitwig Studio | not yet tested | not yet tested | |
| FL Studio | not yet tested | not yet tested | |
| Cakewalk / Sonar | not yet tested | not yet tested | |
| Reason | not yet tested | not yet tested | |
| Umbriel Bass standalone | n/a | n/a | Built and tested with the plugin (see above) |

Not every host loads CLAP plugins. If yours doesn't list Umbriel Bass under CLAP, use the VST3.

## Report a host result

Tried Umbriel Bass in a DAW? Tell us, whether it worked or not: open the
[bug report form](https://github.com/umbriel-audio/umbriel-bass/issues/new?template=bug_report.yml) with a title like
"Host report: REAPER 7.x, VST3". If everything worked, say so under "What happened" and list what you tried under
"Steps to reproduce". The form asks for:

- the host and its exact version, and the plugin format (VST3 or CLAP);
- the Umbriel Bass version, Windows version, audio interface and driver, sample rate and buffer size;
- what you tried: insert on a track, play and record, open and close the editor, save and reopen the project,
  automate a parameter, render or bounce, change the sample rate or buffer size;
- anything odd: a crash, a click, a dropout, the editor drawing wrongly, latency not lining up, a setting not coming
  back.

This table is updated from those reports, with the host version and the Umbriel Bass version they cover.
