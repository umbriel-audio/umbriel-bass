## What and why

<!-- What this changes and why. Link the issue it fixes, if any. -->

## How it was tested

<!-- Tests added or changed (by name), and what else you checked: host, format, sample rate, buffer size. For a
regression test, say how you mutation-checked it (bug reintroduced, test failed with: ...). -->

## Checklist

- [ ] `./build.ps1 -Gates` passes locally (Release build, Release tests and Debug tests)
- [ ] New or changed behaviour has a test that fails without the change
- [ ] Audio-thread code (`processBlock`, `Engine`/`ModelSlot`, `NamModel::process`, `Source/dsp`) still doesn't
      allocate, free, lock, do I/O or throw, or this pull request doesn't touch it
- [ ] User-facing change: its `docs/features/` file and its line in `docs/features/README.md` are updated, or
      there's no user-facing change
- [ ] `docs/ARCHITECTURE.md` still describes the code (signal flow, threads, layout), or nothing there changed
- [ ] New or upgraded dependency, or copied code: its licence is compatible with AGPL-3.0-or-later and
      `THIRD_PARTY_NOTICES.md` is updated, or there's none
- [ ] Every commit is signed off (`git commit -s`) under the [DCO](https://developercertificate.org/)
- [ ] If AI tools helped: I've read, understood and tested every line (see CONTRIBUTING.md)

## Listening notes

<!-- For tone changes: what to listen for, ideally with a before/after clip. Otherwise "n/a". -->
