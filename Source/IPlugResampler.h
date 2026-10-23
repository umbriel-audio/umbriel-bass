#pragma once

// Includes AudioDSPTools' ResamplingContainer outside of iPlug2.
// The container was lifted from iPlug2 and still expects a couple of its constants, and its WDL
// dependency includes <windows.h>, whose min/max macros would break std::min/std::max.

#if defined(_WIN32) && !defined(NOMINMAX)
    #define NOMINMAX
#endif

namespace iplug
{
inline constexpr double PI = 3.14159265358979323846;
}

#ifndef DEFAULT_BLOCK_SIZE
    #define DEFAULT_BLOCK_SIZE 1024 // iPlug2's default
#endif

#include "ResamplingContainer/ResamplingContainer.h"
