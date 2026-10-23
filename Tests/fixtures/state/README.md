# State fixtures

Saved-state blobs from released or pre-release builds. Every one must keep loading (see `Tests/StateV1Tests.cpp`);
never edit or delete a fixture. A new schema version adds a new fixture.

| File | What |
|---|---|
| `session-schema0.bin` | `getStateInformation()` blob from `main @ ef20c70` (schema 0, before `schemaVersion` existed). A2 model + 512-tap cab IR loaded; input 6 dB, output -3.5 dB, Normalize off, Quality Lite, Cab IR off. It was captured from a temporary folder that was then deleted, so its absolute paths never exist: the tests check both the "missing" path and, with the paths pointed at this checkout's files, a full load. |
| `session-schema0.xml` | The same blob's XML, for reading. The `.bin` is what the tests load. |
| `cab-ir-512.wav` | The IR referenced by `session-schema0.bin` (mono float32, 48 kHz). |
| `param-registry-v1.txt` | Snapshot of the parameter registry (`Source/state/ParamIds.h`). Append only. |
