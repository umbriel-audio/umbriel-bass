---
id: session-recall
name: Session recall
status: shipped
since: 2026-10-22 (a91785a)
last-verified: 2026-10-23
---

# Session recall

## What it does

Save a DAW project and reopen it later: your capture, IR and settings come back exactly as you left them. If a
capture or IR file has moved or been deleted, the session still opens, the rest of the rig keeps playing, and the
project keeps remembering which file it was, so nothing is lost when you save again.

## Why it's built this way

- **Nothing changes silently on reopen.** A session that quietly comes back different is worse than one that
  fails loudly, because you may not notice until the mix is done.
- **Parameter IDs are frozen.** DAWs store automation and saved settings by parameter ID. One checked-in registry
  lists every parameter; IDs are never renamed, removed or reused, and a test fails on any change.
- **Versioned sessions with migrations.** Each saved session carries a schema version, and each format change
  ships with a migration and a saved fixture that must keep loading. Newer sessions still open in older builds,
  and a session re-saved by an older build keeps that build's changes.
- **A missing file is remembered, not dropped.** The session stores the file's path, a SHA-256 fingerprint of its
  contents and its name. Losing that because a drive wasn't mounted would silently break the project.

## How it works

- Automatic; the DAW saves and restores the state with the project.
- Missing or unloadable file: that slot plays empty (the chain keeps running), and the panel shows no model. The
  reference is saved back unchanged, so reconnecting the drive and reopening restores it.
- Loading another file into the slot, or clearing it, replaces the remembered reference.
- A session from a newer version loads what this version understands. Out-of-range values are clamped; a corrupt
  or foreign state is ignored and the current settings stay.
- Sessions saved before the Umbriel Bass rename don't load (nothing had been released).
- Tuner Mute is momentary: it is saved, but a session always reopens with it off.

## Proof

- "Parameter registry matches the checked-in snapshot"; "Processor parameters are built from the registry".
- "Schema 0 fixture (pre-v1 build) restores parameters and keeps its missing references"; "Schema 0 fixture loads
  its model and IR when the files are where it says".
- "Saved references carry path, SHA-256 and file hint, and round-trip unchanged"; "Missing model keeps its
  reference, re-saves it unchanged and the chain keeps playing"; "A referenced file that fails to load is kept as
  failed and doesn't leave the old model playing"; "A restored missing reference is dropped once the user clears or
  replaces the slot".
- "A session re-saved by an older build keeps that build's slot changes"; "Unknown future schema loads what it
  knows"; "Out-of-range and malformed values are clamped or defaulted"; "Corrupt, truncated and foreign blobs keep
  the current state and never crash" (fuzzed).
- "State round-trip restores model, IR and parameters"; "Shipped VST3 restores a session with an A2 model and
  matches in-process output".

## Listening sign-off

n/a

## Changelog

- 2026-10-22 `a91785a` — settings, model and IR saved with the session.
- 2026-10-22 `f12cb15` — renamed to Umbriel Bass; sessions from the unreleased earlier build no longer load.
- 2026-10-23 `1ab733f` — state v1: parameter registry snapshot, schema version and migrations, missing-file
  references (path, SHA-256, file name), corrupt-state fuzzing.
- 2026-10-23 — 35 new parameters (version hint 2); sessions saved before them, including the schema 0 fixture,
  load with the new parameters at their defaults; Tuner Mute always reopens off (uncommitted).
