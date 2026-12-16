# Screenshots

The pictures in the [user guide](../user-guide.md). They are rendered from the real editor by the test suite, not
drawn by hand, so they match the build they were made with.

| File | What it shows |
|---|---|
| `editor.png` | The whole editor (dark theme, 100 %), on the Amp + Cab page |
| `editor-light.png` | The same in the light theme |
| `header.png`, `window.png`, `chain-row.png` | The header, the window (low-end view and tuner) and the chain row alone |
| `page-<station>.png` | Each station's page alone: input, comp, envfilter, split, ampcab, eq, translate, output |

## Refreshing them

The ChainRow test category has a shot mode that is off unless an environment variable names a folder:

```powershell
$env:UMBRIEL_WRITE_EDITOR_SHOTS = "$env:TEMP\umbriel-shots"
./build.ps1 -Test -Category ChainRow
Remove-Item Env:UMBRIEL_WRITE_EDITOR_SHOTS
```

Use the Release tests, as above, and not `-Gates`: the Debug run that follows writes the same files again, and a Debug
build is far slower than real time, so its pictures show a pinned CPU readout and an unmeasured sum.

It loads NAM Core's example A2 capture at 48 kHz, switches on Comp, the Env filter, EQ (with a small curve) and
Translate, and plays a synthetic bass riff through the real processor while it drives the editor's tick, so the
sonar, tuner, meters, history graphs and the EQ page's spectrum show a signal. It writes the files above (plus `editor-<station>.png`, the
whole editor on each page, and `chain-row-mode-amp.png` / `chain-row-mode-di.png`, the chain row with the amp alone
and with the DI playing, for layout checks) into that folder; copy the ones listed here into this folder. The code
is `writeEditorShots()` in `Tests/ChainRowTests.cpp`. Keep the total under 3 MB.

## The website uses them too

The page in `site/` shows `editor.png` and the eight `page-<station>.png` files. It keeps no copies of its own:
`tools/site.js` copies them into `site/images` (git-ignored). Run `node tools/site.js --open` for a local preview.
Cloudflare Pages runs the same script as the site's build command when `main` changes, so a refresh here reaches the
site on the next push.
