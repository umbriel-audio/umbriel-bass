// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Process memory for the soak and lifecycle checks. Kept out of the JUCE translation units so <windows.h> stays here.

#include <cstdint>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef PSAPI_VERSION
        #define PSAPI_VERSION 2 // K32GetProcessMemoryInfo, in kernel32: no psapi.lib needed
    #endif
    #include <windows.h>
    #include <psapi.h>
#elif defined(__linux__)
    #include <cstdio>
    #include <unistd.h>
#endif

namespace soak
{
#if defined(_WIN32)
namespace
{
PROCESS_MEMORY_COUNTERS_EX counters()
{
    PROCESS_MEMORY_COUNTERS_EX c {};
    c.cb = sizeof(c);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof(c)))
        return {};
    return c;
}
} // namespace

std::uint64_t workingSetBytes() { return counters().WorkingSetSize; }
std::uint64_t privateBytes() { return counters().PrivateUsage; }

#elif defined(__linux__)
namespace
{
// /proc/self/statm: size resident shared text lib data dt, in pages.
bool statm(unsigned long long& resident, unsigned long long& data)
{
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr)
        return false;
    unsigned long long size = 0, shared = 0, text = 0, lib = 0;
    const int n = std::fscanf(f, "%llu %llu %llu %llu %llu %llu", &size, &resident, &shared, &text, &lib, &data);
    std::fclose(f);
    return n == 6;
}
} // namespace

std::uint64_t workingSetBytes()
{
    unsigned long long resident = 0, data = 0;
    return statm(resident, data) ? resident * (std::uint64_t) sysconf(_SC_PAGESIZE) : 0;
}

std::uint64_t privateBytes()
{
    unsigned long long resident = 0, data = 0;
    return statm(resident, data) ? data * (std::uint64_t) sysconf(_SC_PAGESIZE) : 0;
}

#else
std::uint64_t workingSetBytes() { return 0; }
std::uint64_t privateBytes() { return 0; }
#endif
} // namespace soak
