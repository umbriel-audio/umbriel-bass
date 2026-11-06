// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The player's editor preferences (theme, editor size), kept apart from sessions: nothing here reaches the processor
// or a saved session, so it can never change the sound. One small XML file, <user app data>/Umbriel Audio/Umbriel
// Bass/ui-settings.xml by default; the folder is injectable so tests never touch the real one. Writes go to a temporary
// file that then replaces the old one, so a failed write leaves the previous file intact. A missing, damaged or
// out-of-range file reads as defaults. Message thread only.

#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"

namespace umbriel::ui
{
struct UiSettingsData
{
    ThemeVariant theme = ThemeVariant::dark; // N3: dark is the product theme, light a Settings option
    int editorWidth = 0; // 0: the editor's default size
    // N24: the first-run setup this machine has finished or skipped (0: never). A later build can raise
    // currentSetupVersion to offer a changed setup once more. Old files have no attribute and read as 0.
    int setupVersion = 0;
    static constexpr int currentSetupVersion = 1;
    bool isSetupDone() const noexcept { return setupVersion >= currentSetupVersion; }
    // N3: the base layout width editorWidth was saved under. Files from before N3 have no attribute: they were saved
    // under the 1210 px base, and read back at the same scale on the 1440 px base.
    int editorBaseWidth = currentEditorBaseWidth;
    static constexpr int legacyEditorBaseWidth = 1210, currentEditorBaseWidth = 1440;
    // The saved size at the same scale on a base layout `baseWidth` wide (0: no saved size).
    int editorWidthForBase(int baseWidth) const noexcept
    {
        if (editorWidth <= 0 || editorBaseWidth <= 0)
            return 0;
        return juce::roundToInt((double) editorWidth * baseWidth / editorBaseWidth);
    }

    bool operator==(const UiSettingsData& other) const noexcept
    {
        return theme == other.theme && editorWidth == other.editorWidth && setupVersion == other.setupVersion
            && editorBaseWidth == other.editorBaseWidth;
    }
    bool operator!=(const UiSettingsData& other) const noexcept { return !(*this == other); }
};

class UiSettings
{
public:
    static constexpr const char* fileName = "ui-settings.xml";

    explicit UiSettings(juce::File directory);

    // <user app data>/Umbriel Audio/Umbriel Bass, unless a test redirected it.
    static juce::File defaultDirectory();
    // Points every editor created afterwards at another folder (tests); an empty File restores the default.
    static void setDefaultDirectoryForTesting(const juce::File& directory);

    juce::File getFile() const { return directory.getChildFile(fileName); }

    // Reads the file; defaults for anything missing, unreadable or out of range.
    UiSettingsData load() const;
    // Writes atomically (temporary file, then replace). Returns false, leaving the old file untouched, on failure.
    bool save(const UiSettingsData& data) const;
    // For one of several editors sharing the file: re-reads it and writes only the fields where `changed` differs
    // from `baseline` (what this editor last read or saved), so it never overwrites what another editor saved
    // meanwhile. Atomic like save(); returns false (file untouched) on failure, true when there was nothing to write.
    bool saveChanges(const UiSettingsData& baseline, const UiSettingsData& changed) const;

    // Test seam: makes the next saves fail after writing the temporary file, before replacing the real one.
    void simulateFailedReplaceForTesting(bool fail) { failReplace = fail; }

    static std::unique_ptr<juce::XmlElement> toXml(const UiSettingsData& data);
    static UiSettingsData fromXml(const juce::XmlElement* xml);

private:
    juce::File directory;
    bool failReplace = false;
};
} // namespace umbriel::ui
