// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The rig library (N23): factory rigs embedded in the binary (rigs/factory/*.json, in factoryOrder) plus the player's
// own rigs, one JSON file each in <user app data>/Umbriel Audio/Umbriel Bass/Rigs. The folder is injectable and the
// environment variable UMBRIEL_BASS_RIGS (an absolute path) redirects the default, so tests never touch the real one.
//
// Ids: "factory:<slug>" (the embedded file's name) and "user:<file stem>". A user rig's file stem comes from its name
// through safeFileStem() (no path separators, reserved device names or control characters), so a hostile name can't
// leave the folder. Saving writes a temporary file and renames it over the target, so a failed write leaves the old
// file intact. Files that don't parse (or are too large) are skipped and listed in getSkippedFiles(). Factory rigs
// can't be deleted. Message thread only: everything here allocates and touches files.

#include <functional>
#include <utility>
#include <vector>

#include "Rig.h"

namespace umbriel::state
{
struct RigLibraryEntry
{
    juce::String id;
    Rig rig;
    bool factory = false;
    juce::File file; // user rigs: the file it was read from
};

class RigLibrary
{
public:
    static constexpr const char* factoryPrefix = "factory:";
    static constexpr const char* userPrefix = "user:";
    static constexpr const char* diStarterId = "factory:di-starter";
    static constexpr int maxNameLength = 64;
    static constexpr juce::int64 maxFileBytes = 256 * 1024;
    // The factory rigs' slugs in library order (the embedded files must be exactly these; a test checks it).
    static const juce::StringArray& factoryOrder();

    // <user app data>/Umbriel Audio/Umbriel Bass/Rigs
    static juce::File defaultDirectory();
    // UMBRIEL_BASS_RIGS when it holds an absolute path, otherwise defaultDirectory().
    static juce::File activeDirectory();

    explicit RigLibrary(juce::File userDirectory = activeDirectory());
    const juce::File& getDirectory() const noexcept { return directory; }

    // The embedded factory rig files: (slug, JSON text) in the order the binary holds them.
    struct EmbeddedRig
    {
        juce::String slug, json;
    };
    static std::vector<EmbeddedRig> embeddedFactoryRigs();

    // Factory rigs first (factoryOrder), then user rigs by name (natural, case-insensitive order). Rebuilds the
    // skipped list.
    std::vector<RigLibraryEntry> list();
    const juce::StringArray& getSkippedFiles() const noexcept { return skipped; }
    // One rig by id; false if there is no readable rig with that id.
    bool find(const juce::String& id, RigLibraryEntry& out) const;

    // A rig name as saved: control characters become spaces, outer spaces go, at most maxNameLength characters. Every
    // other character is kept, the same on every platform and locale (use it instead of juce::String::trim(), whose
    // iswspace() reads U+2000A as a line feed on Windows).
    static juce::String cleanName(const juce::String& name);
    // A file stem for a rig name, empty when the name has nothing usable.
    static juce::String safeFileStem(const juce::String& name);
    // The id a user rig with this name is saved under (empty when the name is unusable).
    static juce::String userIdFor(const juce::String& name);
    bool userRigExists(const juce::String& name) const;
    // Saves (or overwrites) the user rig named rig.name; the name is trimmed and capped at maxNameLength.
    juce::Result saveUserRig(Rig rig, juce::String* newId = nullptr);
    // Deletes a user rig; refuses factory rigs and unknown ids.
    juce::Result deleteRig(const juce::String& id);

    static bool isFactoryId(const juce::String& id) { return id.startsWith(factoryPrefix); }
    static bool isUserId(const juce::String& id) { return id.startsWith(userPrefix); }

    // Test hook: called with the temporary file after it is written and before the rename; false simulates a
    // failure at that point (disk full, crash).
    std::function<bool(const juce::File& temp)> beforeCommitForTesting;

private:
    static const std::vector<std::pair<RigLibraryEntry, juce::String>>& factoryEntries();
    juce::File fileForStem(const juce::String& stem) const { return directory.getChildFile(stem + ".json"); }
    bool readUserRig(const juce::File& file, RigLibraryEntry& out) const;
    juce::Result writeAtomically(const juce::File& target, const juce::String& text);

    juce::File directory;
    juce::StringArray skipped;
};
} // namespace umbriel::state
