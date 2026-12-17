---
id: session-recall
name: Session recall
status: shipped
since: 2026-10-22 (7af72bf)
last-verified: 2026-10-29
---

# Session recall

## What it does

Save a DAW project and reopen it later: your capture, IR and settings come back exactly as you left them. Every
capture and IR you load is also kept in a local model store, so a project still finds its files after you move,
rename or delete the originals. If a file can't be found anywhere, the project still opens, the slot is marked
missing (with "Locate / Reconnect" actions for the editor to show), the rest of the rig keeps playing (the amp
slot passes your DI through), and the project keeps remembering which file it was, so nothing is lost when you
save again. You can also choose to carry your own capture files inside the project, so it opens on another
computer.

## Why it's built this way

- **Nothing changes silently on reopen.** A session that quietly comes back different is worse than one that
  fails loudly, because you may not notice until the mix is done. So a file that has changed since the session was
  saved is never treated as a match.
- **Parameter IDs are frozen.** DAWs store automation and saved settings by parameter ID. One checked-in registry
  lists every parameter; IDs are never renamed, removed or reused, and a test fails on any change.
- **Versioned sessions with migrations.** Each saved session carries a schema version, and each format change
  ships with a migration and a saved fixture that must keep loading. Newer sessions still open in older builds,
  and a session re-saved by an older build keeps that build's changes.
- **Files are found by their content.** The session stores each file's path, a SHA-256 fingerprint of its
  contents, its name and where it came from. The fingerprint finds the file's copy in the model store when the
  path doesn't hold it, and proves a file is the right one whatever it is called.
- **References by default; embedding is opt-in and only for your own files.** Projects stay small unless you ask
  for the files to travel with them. Captures downloaded from TONE3000 are never embedded until TONE3000 permits
  it.

## How it works

- Automatic; the DAW saves and restores the state with the project.
- **Model store:** every file that loads is copied into the store, named by its fingerprint
  (`<user app data>/Umbriel Audio/Umbriel Bass/models/`; set the `UMBRIEL_BASS_MODEL_STORE` environment variable to
  an absolute folder to move it, e.g. for a portable setup). Copies are written to a temporary file and renamed into
  place, so a crash never leaves a half-written entry; every copy is re-checked against its fingerprint before it
  is used, so a damaged or tampered copy is ignored. A small index keeps each file's original name; if it is
  damaged it is rebuilt. A file from TONE3000 also gets a small marker file beside it that is written once and never
  removed, so "never embed this" survives a damaged index and several Umbriel Bass instances sharing the store. Store
  folders with non-ASCII names work.
- **On reopen, each slot looks for its file in this order:**
  1. the saved path, if the file there has the saved fingerprint (or the session is older than fingerprints);
  2. the store's copy of that fingerprint (the original moved, or the path now holds a different file);
  3. a different file at the saved path and no copy of the original anywhere: it plays, marked **changed**, and
     the project keeps the original fingerprint until you confirm the file;
  4. otherwise the slot is **missing**.
- **Missing or unloadable file:** that slot plays nothing (the chain keeps running in DI) and the file name is
  kept for display. **Locate…** picks the file; you're told if it isn't the same file the session was saved with
  (it still plays). **Reconnect** looks again, e.g. after plugging a drive back in. The reference is saved back
  unchanged until you do either. (The processor provides these; the editor's placeholder card comes in a later
  step.)
- **Embed files in the project** (off by default; saved with the project, not automatable): your own captures and
  IRs are stored inside the project, up to 16 MB in total (any single file Umbriel Bass can load fits; a slot that
  would go over is saved as a reference only). Reopening extracts them into the store and plays them. TONE3000
  captures are never embedded, even when loaded from disk or saved by the DAW while the file is still being copied
  into the store (the file and its reference are installed together). A source a newer version wrote is kept as
  written and not embedded.
- Loading another file into the slot, or clearing it, replaces the remembered reference. A Full/Lite switch keeps
  it, unless the file was overwritten since it loaded: the switch then plays the new bytes and the reference is
  taken from them, so the project never claims the old fingerprint for a different capture.
- A session from a newer version loads what this version understands. Out-of-range values are clamped; a corrupt
  or foreign state is ignored and the current settings stay.
- Sessions saved before the Umbriel Bass rename don't load (nothing had been released).
- Every parameter reopens exactly as saved, Tuner Mute included (like Mute).
- The session also remembers the current [rig](rigs.md) (its id and name), which older versions ignore.

## Proof

- "Parameter registry matches the checked-in snapshot"; "Processor parameters are built from the registry".
- "Schema 0 fixture (pre-v1 build) restores parameters and keeps its missing references"; "Schema 0 fixture loads
  its model and IR when the files are where it says"; "Old fixtures still load; a v1 session finds its moved files
  in the store" (schema 0, and a v1 session captured from the build before the store existed).
- "Saved references carry path, SHA-256 and file hint, and round-trip unchanged"; "Missing model keeps its
  reference, re-saves it unchanged and the chain keeps playing"; "A referenced file that fails to load is kept as
  failed and doesn't leave the old model playing"; "A restored missing reference is dropped once the user clears or
  replaces the slot".
- Model store: "Import names entries by SHA-256 (known vector) and is idempotent"; "Import refuses other file
  types, empty and oversized files; find refuses malformed hashes"; "An interrupted import leaves no entry, and a
  leftover partial entry is ignored and repaired"; "A tampered entry is ignored, and a corrupt index is tolerated
  and rewritten"; "A moved original resolves from the store; its reference is saved again unchanged" (also: a
  Full/Lite switch keeps the reference; a hash-only rig reference resolves); "Missing everywhere: placeholder
  status, reference kept across save/load, the chain keeps playing"; "A different file at the saved path: the
  store's original wins, else it plays flagged as changed"; "Relink loads the chosen file and reports whether it
  matches the reference"; "Embedding round-trip: on carries the bytes and restores them; off saves references
  only"; "Embedding cap: slots beyond the budget stay references, and oversized data is not read"; "A TONE3000
  model is never embedded, whatever the session or path says"; "A session saved while a TONE3000 model is being
  copied into the store doesn't embed it"; "A hash the store records as TONE3000 is never embedded, even under a
  local reference"; "A non-local source survives a lost or corrupt index, and an unknown source is never made
  local"; "The store works under a non-ASCII folder"; "A Quality switch after the file was overwritten never keeps
  claiming the old hash" (also: a slot flagged changed stays flagged across a switch); "The test run never touches the real app-data
  store, and processors write only inside their root".
- Mutation checks (each made the named test fail, then was restored): store lookup without re-hashing; writing
  the entry in place instead of temp + rename; no store fallback on restore; embedding without the source check
  (at write and at read); no embedding cap; a Full/Lite switch dropping the reference; a changed file claimed as a
  match; TONE3000 source not sticky in the store; a Full/Lite switch carrying the reference over without re-checking
  the file (and re-checking it against the reference's hash instead of the loaded bytes, which loses the changed
  flag); recording the reference after the install; no store-source check when embedding; no marker file; unknown
  sources mapped to local.
- "A session re-saved by an older build keeps that build's slot changes"; "Unknown future schema loads what it
  knows"; "Out-of-range and malformed values are clamped or defaulted"; "Corrupt, truncated and foreign blobs keep
  the current state and never crash" (fuzzed).
- "State round-trip restores model, IR and parameters"; "Shipped VST3 restores a session with an A2 model and
  matches in-process output".

## Listening sign-off

n/a

## Changelog

- 2026-10-22 `7af72bf` — settings, model and IR saved with the session.
- 2026-10-22 `d8b2ac0` — renamed to Umbriel Bass; sessions from the unreleased earlier build no longer load.
- 2026-10-23 `4591b74` — state v1: parameter registry snapshot, schema version and migrations, missing-file
  references (path, SHA-256, file name), corrupt-state fuzzing.
- 2026-10-23 — 35 new parameters (version hint 2); sessions saved before them, including the schema 0 fixture,
  load with the new parameters at their defaults; Tuner Mute always reopens off (`9d5ef1a`).
- 2026-10-29 — local model store (content-addressed, crash-safe, verified); restore order path, store, changed,
  missing; Locate / Reconnect in the processor API for the editor; opt-in embedding of your own files (16 MB cap,
  never TONE3000) (a8b7ad3).
- 2026-10-29 — review fixes: a Full/Lite switch re-checks the file before keeping the reference; references are
  installed with their model (no save sees one without the other); TONE3000 marker files; unknown sources kept;
  non-ASCII store paths on Linux/macOS (a8b7ad3).
- 2026-10-30 — Tuner Mute restores as saved; the editor gained Locate… notes and Reconnect (fa58159).
