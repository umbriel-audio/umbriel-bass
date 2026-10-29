# State fixtures

Saved-state blobs from released or pre-release builds. Every one must keep loading (see `Tests/StateV1Tests.cpp`);
never edit or delete a fixture. A new schema version adds a new fixture.

| File | What |
|---|---|
| `session-schema0.bin` | `getStateInformation()` blob from `main @ 4acfa12` (same tree as `ef20c70`; schema 0, before `schemaVersion` existed). A2 model + 512-tap cab IR loaded; input 6 dB, output -3.5 dB, Normalize off, Quality Lite, Cab IR off. Captured on Windows, so it holds Windows paths (`U:\UmbrielFixtures\A2.nam`, `U:\UmbrielFixtures\cab-ir-512.wav`); on macOS/Linux it is also a session from another OS. `U:` was a `subst` drive mapped to a temporary folder for the capture and removed afterwards, so these paths never exist: the tests check both the "missing" path and, with the paths pointed at this checkout's files, a full load. How: a temporary `UnitTest` in a worktree of that commit loaded both files from `U:\UmbrielFixtures`, set the parameters through the processor and wrote the blob and its XML (`XmlElement::writeTo`). Re-captured once that way to replace a personal temp path; apart from the paths and the length field, the bytes match the first capture. |
| `session-schema0.xml` | The same blob's XML, for reading. The `.bin` is what the tests load. |
| `session-schema1.bin` | `getStateInformation()` blob from `main @ 08d7219` (schema 1, before the model store, the Slot `source` attribute and embedding existed; see `Tests/ModelStoreTests.cpp`). A2 model + 512-tap cab IR loaded from `U:\UmbrielFixtures\` (a `subst` drive, removed afterwards, so the paths never exist); input 6 dB, output -3.5 dB, Normalize off, Quality Lite, Comp on, EQ Bass +3 dB, everything else default. The Slot elements carry the SHA-256 of `A2.nam` (NAM example models) and `cab-ir-512.wav`, so the tests check both "missing" and "found in the model store by hash". How: a temporary block in `StateV1Tests` (reverted) in the N16 worktree before any N16 change was built. |
| `session-schema1.xml` | The same blob's XML, for reading. |
| `cab-ir-512.wav` | The IR referenced by `session-schema0.bin` and `session-schema1.bin` (mono float32, 48 kHz). |
| `param-registry-v1.txt` | Snapshot of the parameter registry (`Source/state/ParamIds.h`). Append only. |
