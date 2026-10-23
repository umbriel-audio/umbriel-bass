# SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
# SPDX-License-Identifier: AGPL-3.0-or-later

# FetchContent PATCH_COMMAND for clap-juce-extensions 7adee3a (run with the checkout as the working directory).
# Fixes two CLAP spec violations in its wrapper that clap-validator reports for Umbriel Bass:
#  1. Main ports were declared an in-place pair even when their channel counts differ (our default layout is mono
#     in, stereo out). CLAP in-place pairs must have matching layouts ("process-audio-*-in-place").
#  2. Loading state didn't ask the host to rescan parameter values, so hosts kept showing the old values
#     (clap/ext/params.h, "Loading a preset"; "state-reproducibility-*").
# Idempotent, and fails loudly if the upstream code moved, so a pin bump can't silently drop a fix.

set(file "src/wrapper/clap-juce-wrapper.cpp")
file(READ "${file}" text)
string(REPLACE "\r\n" "\n" text "${text}")

if(text MATCHES "UMBRIEL_PATCHED")
    return()
endif()

set(inPlaceOld [=[        if (processor->getBus(!isInput, (int)index) != nullptr)
        {]=])
set(inPlaceNew [=[        // UMBRIEL_PATCHED: in-place pairs need matching channel counts.
        const auto otherBus = processor->getBus(!isInput, (int)index);
        if (otherBus != nullptr && otherBus->getDefaultLayout().size() == busDefaultLayout.size())
        {]=])

set(stateOld [=[        processor->setStateInformation(chunkMemory.getData(), (int)chunkMemory.getSize());
        chunkMemory.reset();
        return true;]=])
set(stateNew [=[        processor->setStateInformation(chunkMemory.getData(), (int)chunkMemory.getSize());
        chunkMemory.reset();

        // UMBRIEL_PATCHED: CLAP requires a values rescan after a state load.
        if (_host.canUseParams())
            _host.paramsRescan(CLAP_PARAM_RESCAN_VALUES);
        return true;]=])

foreach(pair IN ITEMS inPlace state)
    string(FIND "${text}" "${${pair}Old}" position)
    if(position LESS 0)
        message(FATAL_ERROR "clap-juce-extensions patch '${pair}' no longer applies to ${file}; re-check it against the new pin")
    endif()
    string(REPLACE "${${pair}Old}" "${${pair}New}" text "${text}")
endforeach()

file(WRITE "${file}" "${text}")
message(STATUS "Patched clap-juce-extensions (in-place pairs, state-load rescan)")
