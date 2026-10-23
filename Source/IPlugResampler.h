// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Includes AudioDSPTools' Lanczos resampler outside of iPlug2. It was lifted from iPlug2 and still
// expects iplug::PI, plus std::cerr (used only in its constructor, for fractional sample rates).
// RealtimeResampler.h builds the host <-> model rate container on top of it.

#if defined(_WIN32) && !defined(NOMINMAX)
    #define NOMINMAX
#endif

#include <iostream>

namespace iplug
{
inline constexpr double PI = 3.14159265358979323846;
}

#include "ResamplingContainer/Dependencies/LanczosResampler.h"
