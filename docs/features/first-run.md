---
id: first-run
name: First-run setup ("Bass-ready")
status: building
since: 2026-11-05 (uncommitted)
last-verified: 2026-11-05
---

# First-run setup ("Bass-ready")

## What it does

The first time you open Umbriel Bass on a computer, a short setup walks you through getting your bass ready: say
whether it has passive or active pickups (and give it a name if you like, "My Alembic"), set the input trim with a live
meter, calibrate it (play your loudest note, optionally play normally), and pick a starting rig, with the DI starter
already chosen. Finish saves the bass profile, selects it and loads the rig. **Skip setup** at any point leaves
everything exactly as it was. Settings > **Set up Umbriel...** runs it again any time.

## Why it's built this way

Calibration is what makes Comp, Low Glue and Drive mean the same on every bass, so a new player should meet it first,
in the right order: the input trim comes before calibration because calibration measures the bass after the trim (the
gain order is trim -> calibration gain -> Comp -> Drive). The setup reuses the Calibrate dialog's steps rather than a
second calibration, and nothing is committed until Finish, so skipping is always safe. A computer that already has a
bass profile belongs to an existing player: the setup never interrupts them.

## How it works

- **When it shows**: on the first editor open on a computer (plugin or standalone) when the setup was never finished
  or skipped and no bass profile exists. A profile already there marks the setup done silently. Only one editor at a
  time shows it; another editor's Settings > Set up Umbriel... waits until it is closed.
- **Steps** (Back, Next and Skip setup on each; Escape skips):
  1. Welcome: Passive / Active, and an optional name ("My bass" when left empty).
  2. "Set your input trim first": the Input trim control (the existing parameter; each change is one host gesture),
     a held peak meter, and guidance: loudest notes around -12 to -6 dBFS, never clipping; a "No signal" hint below
     -60 dBFS.
  3. Calibrate: Start, play your loudest note (about 2 s), then play normally for 10 s or skip that part. The result
     is kept for Finish. Leaving the step mid-recording stops it. Changing the bass type, or Input trim (on the trim
     step or from the host), after calibrating clears the calibration with a short reason, and Start calibrates
     again: calibration measures the bass after the trim. Next without calibrating is allowed (default, pending
     Peter's ruling): Finish then creates no profile and the done step says "Not calibrated yet".
  4. Pick a starting rig: the rig library's list, the DI starter preselected.
  5. Done: where things are (Calibrate again and add basses from the header's Bass profile picker; rigs in the header).
     **Finish** loads the rig first, then saves and selects the profile (if calibrated). A rig that fails to load
     commits nothing and says why ("Couldn't load "DI starter": ..."); Back picks another rig, or Finish again finishes
     without one (the profile is saved once). A profile that fails to save (a disk error) keeps the setup open with
     the reason; the rig, already loaded by then, stays loaded.
- **Skip setup** stops any recording, puts Input trim back where it was, creates no profile and loads nothing; the
  setup counts as done.
- Closing the plugin window mid-setup counts as Skip setup (default, pending Peter's ruling): nothing changes (Input
  trim put back) and the setup counts as done, so it doesn't show again on its own.
- Only a processor made by a plugin wrapper or the standalone runs the first-open check. The test and soak binaries
  create processors directly (no wrapper), so their editors never show it or read or mark the machine's real
  settings; the FirstRun tests turn it on for their per-run folders. Hosting the real plugin (pluginval, a DAW) does
  run it, against the real settings.
- The "done" mark lives in the editor preferences file (ui-settings.xml, `setupVersion`), never in sessions; older
  files read as not done. Two open editors merge their changes without undoing each other's mark.
- The rig step lists the rig library (factory starter rigs first, then the player's own) and loads the pick through
  the same gapless rig switch as the header. Known limit: the trim
  meter reads after the active bass profile's calibration gain, so when re-running the setup with a profile selected
  the guidance reflects that profile.

## Proof

Tests in the "FirstRun" category (`UmbrielBassTests FirstRun`), headless, with per-run UI settings and profile folders:

- "UI settings: the setup flag round-trips; old files read as not done; the merge keeps it" (mutation-checked: without
  the setupVersion merge in `saveChanges`, the flag is lost after another editor's theme change).
- "When it shows: never done and no profile; an existing profile marks it done silently" (mutation-checked: ignoring
  the profile shows the setup to existing users).
- "Test and soak binaries: an editor of a processor no plugin wrapper made never runs the first-open check; the plugin
  wrappers and the standalone do" (mutation-checked: without the wrapper check the wrapper-less editor shows it).
  The soak's editor cycles also fail if an editor shows it.
- "Shows on the first editor open with no profile; Skip setup marks it done; the next open is bare".
- "Closing the editor mid-setup counts as Skip setup: first run done, Input trim back, nothing saved"
  (mutation-checked).
- "Tooltips: the editor owns one TooltipWindow in plugin hosts, none in the standalone (its window has one)"
  (mutation-checked both ways).
- "A machine with a bass profile is an existing user: no setup, the flag set silently".
- "Setup done: no profile, still no setup".
- "Two editors: only one shows the setup" (mutation-checked: without the open-count guard both editors show it).
- "Settings > "Set up Umbriel..." re-runs it any time".
- "Skip setup at step 1..5 ... changes nothing": every parameter, the profile selection, no profile, no rig load
  (mutation-checked: without restoring the trim, steps 3-5 report a changed parameter).
- "Full path: bass type, name, trim (one gesture), calibration, rig; Back keeps choices; Finish commits": a synthetic
  A1 note at -14 dBFS through the real recorder and analyser gives an active, calibrated profile named "My Alembic",
  selected, and the chosen rig loaded once; one gesture per trim change; nothing committed before Finish.
- "A rig that fails to load commits nothing and says why; Finish again finishes without it, one profile"
  (mutation-checked: saving the profile before the rig leaves a profile behind a failed Finish; retrying the failed
  rig on every Finish never finishes).
- "Input trim changed after calibrating clears the calibration, with the reason; Finish saves no profile"
  (mutation-checked: without the check the stale calibration is kept; with the reason set after the cancel, the done
  step misses it). A host trim change on the done step updates it at once.
- "Trim step: the meter, the peak readout and the guidance follow the input level": sines at -30, -9 and -3 dBFS
  through the real processor give "A bit quiet", "Good" and "A little hot" (mutation-checked: a tick that doesn't
  read the input meter stays at "No signal").
- "Accessibility: every step's controls are named, and Tab goes controls -> Next -> Back -> Skip setup".

## Listening sign-off

n/a (non-tonal feature)

## Changelog

- 2026-11-05 — First-run setup: five steps over the editor, Skip setup changes nothing, Settings > Set up Umbriel...,
  `setupVersion` in the UI settings; the rig step uses the rig library (uncommitted).
- 2026-11-05 — Review fixes: Finish loads the rig before saving the profile (a failed rig commits nothing; Finish
  again goes on without it); a trim change after calibrating clears the calibration; the first-open check needs a
  plugin wrapper (test and soak binaries are safe); closing the window mid-setup counts as Skip; trim meter test;
  editor tooltips in plugin hosts (uncommitted).
