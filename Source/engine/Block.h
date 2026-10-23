// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <concepts>

namespace engine
{
// What every engine-rate stage is prepared for.
struct EngineSpec
{
    double sampleRate = 48000.0;
    int maxBlockSize = 512;
};

// The contract for engine stages. Blocks are plain members of the Engine (no per-block heap objects, no virtual
// dispatch in the inner loop), so it's a concept rather than a base class.
//   prepare(spec)    allocates; message thread only, never while process() can run.
//   process(io, n)   in place, n <= spec.maxBlockSize; real-time safe (no allocation, locks, I/O or exceptions).
//   reset()          clears signal state without allocating.
//   latencySamples() delay the block adds, in engine-rate samples.
template <typename T>
concept Block = requires(T& block, const T& constBlock, const EngineSpec& spec, float* io, int n) {
    block.prepare(spec);
    block.process(io, n);
    block.reset();
    { constBlock.latencySamples() } -> std::convertible_to<int>;
};
} // namespace engine
