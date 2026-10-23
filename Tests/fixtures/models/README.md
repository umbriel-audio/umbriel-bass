# Model fixtures

Hand-written `.nam` files for `Tests/ModelRobustnessTests.cpp` (category ModelRobustness). Each is either a valid
capture that must load or a damaged one that must be rejected with a specific readable error; the expected message
for each is in the test. The fuzz corpus is generated at test time from NAM Core's example models, not stored here.

Most are variations of `tiny-wavenet.nam`: a one-layer, one-channel WaveNet whose 8 weights make it a `tanh`
(rechannel 1, conv weight and bias 2, input mixin 1, layer 1x1 weight and bias 2, head 1, head scale 1).

| File | What |
|---|---|
| `tiny-wavenet.nam` | Valid; loads. |
| `truncated-weights.nam`, `extra-weights.nam` | 7 and 9 weights instead of 8. |
| `infinite-weight.nam` | A weight written as `1e999` (the JSON parser refuses it). |
| `out-of-range-weight.nam` | A weight of `3.5e38`, finite as a double but not as a float. |
| `exploding-output.nam`, `overflowing-output.nam`, `silent-output.nam` | Valid files whose output is +600 dB, infinite or zero: only the validation render catches them. |
| `unsupported-architecture.nam`, `unsupported-version.nam` | `"Transformer"`; file format `9.0.0`. |
| `zero-groups.nam`, `huge-channels.nam`, `wrong-type.nam` | `groups_input` 0 (NAM would divide by it); 100000 channels; `"channels": "one"`. |
| `mismatched-sizes.nam` | `condition_size` 2 while the condition is the 1-channel input (an out-of-bounds product in NAM). |
| `missing-dilations.nam`, `missing-activation.nam` | A required layer setting removed. |
| `prelu-slopes.nam` | Valid; loads. The activation is a per-channel PReLU with one slope for its one channel. |
| `prelu-empty-slopes.nam`, `prelu-wrong-slopes.nam` | The same with no slopes (NAM divides by the list's length) and with two. |
| `convnet.nam` | A valid two-channel ConvNet, refused because NAM's ConvNet allocates memory on every audio block. |
| `cut-short.nam`, `not-json.nam`, `empty.nam`, `deeply-nested.nam` | The first 200 bytes of `tiny-wavenet.nam`; plain text; 0 bytes; arrays nested 100 deep. |
