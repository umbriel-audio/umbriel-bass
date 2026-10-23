// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Counts heap allocations and frees made by the calling thread between begin() and end(),
// so tests can prove the audio path is real-time safe.
//
// Coverage differs by build:
//   - MSVC Debug: hooks the CRT debug heap, catching malloc/free (incl. Eigen) and new/delete.
//   - Otherwise: replaces global operator new/delete, catching C++ allocations only.
// Other threads (e.g. JUCE's timer thread) are never counted.
namespace alloc_tracker
{
void begin();
int end();
bool coversMalloc();
} // namespace alloc_tracker
