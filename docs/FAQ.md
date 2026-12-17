# FAQ

Short answers. The [user guide](user-guide.md) has the details.

## Is it free?

Yes. Umbriel Bass is free to download and use, and its source code is open. It needs no account and has no time
limit. (A TONE3000 account, free, is only needed if you want to browse TONE3000 from inside the plugin.)

## What does the AGPL licence mean for me?

Umbriel Bass is licensed under the GNU AGPL v3 or later ([LICENSE](../LICENSE)). For players:

- You can use it for anything, including paid sessions, gigs and commercial releases. The licence covers the
  plugin's code, not the music you make with it.
- You can share copies of the plugin with anyone.
- If you change the plugin's code and give your changed version to others (or let others use it over a network), you
  must offer them its source code under the same licence.

This is a plain summary, not legal advice; the licence text is what counts.

## Is there a Mac version?

Not yet. Today there are Windows x64 builds only (VST3, CLAP and the standalone app). macOS and Linux builds are a
welcome contribution; see [CONTRIBUTING.md](../CONTRIBUTING.md).

## Which captures can I load?

- **NAM captures** (`.nam` files): standard NAM captures (A1) and A2 captures. A2 captures can switch between
  **Full** and **Lite** sizes with **Quality** in the header; Lite uses much less CPU.
- **Cab impulse responses** (`.wav`): mono or stereo, any sample rate, up to 3 seconds.

Files up to 16 MB load. A damaged file is refused with a plain reason and whatever was playing keeps playing.
Umbriel Bass doesn't come with any captures: use your own, or find bass amps and pedals on
[TONE3000](https://www.tone3000.com).

## Why should I calibrate?

Basses differ a lot in output: an active bass can be many dB hotter than a passive one. Calibrating (play your
loudest note for about two seconds) saves a profile for that bass, so Comp Amount means "this many dB off your
loudest note", Low Glue works on your low end and Drive's 0 dB point is the same on every bass. Rigs then sound the
same whichever bass you plug in. It takes under a minute, once per bass. See
[Calibration and bass profiles](features/calibration.md).

## Why is my capture split?

When you load a capture, Umbriel Bass splits your bass in two at 150 Hz: below the split your bass stays clean, above it
goes through the capture. Drive a capture hard and your low B still stays tight, instead of turning muddy or "farty".
Umbriel Bass also lines the two bands up in phase, so they add back without a hollow spot.

Don't want it? Set **Mode** to **Amp** to hear the capture alone, full range, as it was captured, or **Blend** for a
full-range clean/amp mix. Drag the Split line in the display to move the split. See
[Split amp](features/split-amp.md).

## Does it need the internet?

No. Umbriel Bass works completely offline. The only thing that goes online is the optional TONE3000 browser, and only
when you use it. A capture you downloaded from TONE3000 before is kept on your computer and loads offline.

## What about latency?

- At a 48 kHz session Umbriel Bass adds no latency.
- At other sample rates it converts to 48 kHz and back, which adds a small fixed delay. Umbriel Bass reports that delay to
  your DAW, so your recordings line up with everything else, and it doesn't change when you load a capture or IR.
- A capture trained at a rate other than 48 kHz adds its own small delay while it's loaded; that's reported too.
- The limiter, phase alignment and Translate add no latency.

What you feel while playing is mostly your audio interface's buffer. Use ASIO and a small buffer (for example 64 or
128 samples) for live playing. See [Latency and sample rates](features/latency-and-sample-rates.md).

## Why does Windows say "Windows protected your PC"?

The builds aren't code-signed yet. Windows SmartScreen shows that warning for downloads from publishers it doesn't
recognise. Click **More info**, then **Run anyway**. Code signing is planned; until then, only run files you
downloaded from this project's [Releases page](https://github.com/umbriel-audio/umbriel-bass/releases), and if
you want to be sure, check them against that release's `SHA256SUMS.txt` (see the [README](../README.md#get-it)).

## Where are my rigs and settings, and does uninstalling delete them?

In `%APPDATA%\Umbriel Audio\Umbriel Bass` (rigs in `Rigs\`, bass profiles in `profiles\`, copies of loaded files in
`models\`, standalone autosaves in `standalone\`). The uninstaller never deletes that folder.

## How do I report a bug or a DAW that works?

Use the [bug report form](https://github.com/umbriel-audio/umbriel-bass/issues/new?template=bug_report.yml). For host
results, see [HOSTS.md](HOSTS.md). Security problems go privately: see [SECURITY.md](../SECURITY.md).
