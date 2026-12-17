# SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
# SPDX-License-Identifier: AGPL-3.0-or-later

# FetchContent PATCH_COMMAND for JUCE 9.0.3 (run with the checkout as the working directory).
# Fixes a memory leak in JUCE's Windows accessibility code: every "name changed" or "value changed" event for a
# control with a text value (a label, a slider's text box, a combo box) builds a VARIANT holding a BSTR
# (SysAllocString) and nothing ever frees it. With an editor open and a host automating parameters that is two or
# three small blocks per control update, for as long as the editor stays open: the 8-hour soak grew by about 90 MB.
# sendAccessibilityPropertyChangedEvent() receives the VARIANT by value from callers that never touch it again, so
# it now clears it after raising the event. JUCE's master and develop branches had the same code on 2026-12-17.
# Idempotent, and fails loudly if the upstream code moved, so a pin bump can't silently drop the fix.

set(file "modules/juce_gui_basics/native/accessibility/juce_Accessibility_windows.cpp")
file(READ "${file}" text)
string(REPLACE "\r\n" "\n" text "${text}")

if(text MATCHES "UMBRIEL_PATCHED")
    return()
endif()

set(old [=[        uiaWrapper->raiseAutomationPropertyChangedEvent (provider, property, oldValue, newValue);
    });
}]=])
set(new [=[        uiaWrapper->raiseAutomationPropertyChangedEvent (provider, property, oldValue, newValue);
    });

    // UMBRIEL_PATCHED: the VARIANT is ours to free; a string value's BSTR leaked on every event.
    VariantClear (&newValue);
}]=])

string(FIND "${text}" "${old}" position)
if(position LESS 0)
    message(FATAL_ERROR "The JUCE accessibility patch no longer applies to ${file}; re-check it against the new pin")
endif()
string(REPLACE "${old}" "${new}" text "${text}")

file(WRITE "${file}" "${text}")
message(STATUS "Patched JUCE (Windows accessibility events free their BSTR)")
