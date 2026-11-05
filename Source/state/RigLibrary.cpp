// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RigLibrary.h"

#include <algorithm>

#include "UmbrielRigData.h" // juce_add_binary_data(UmbrielRigData ...): rigs/factory/*.json

namespace umbriel::state
{
namespace
{
// Only the space itself: juce::String::trim() uses iswspace(), which on Windows reads a character outside 16 bits by
// its low 16 bits (U+2000A as a line feed) and strips it.
juce::String trimSpaces(const juce::String& s)
{
    return s.trimCharactersAtStart(" ").trimCharactersAtEnd(" ");
}

bool isReservedDeviceName(const juce::String& stem)
{
    // Windows refuses these as file names whatever the extension.
    const auto base = trimSpaces(stem.upToFirstOccurrenceOf(".", false, false)).toUpperCase();
    static const juce::StringArray reserved { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5",
                                              "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4",
                                              "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
    return reserved.contains(base);
}

// Control characters (C0, DEL, C1) and invalid code points become spaces; every other character is kept. A fixed
// rule, not iswprint(), whose answer depends on the platform and locale (glibc's C locale calls "ä" unprintable).
bool isNameCharacter(juce::juce_wchar c)
{
    const auto u = (juce::uint32) c;
    return u >= 0x20 && !(u >= 0x7f && u < 0xa0) && !(u >= 0xd800 && u < 0xe000) && u != 0xfeff && u != 0xfffe
           && u != 0xffff && u <= 0x10ffff;
}
} // namespace

juce::String RigLibrary::cleanName(const juce::String& name)
{
    juce::String s;
    for (auto c : name)
        s << (isNameCharacter(c) ? juce::String::charToString(c) : juce::String(" "));
    return trimSpaces(trimSpaces(s).substring(0, maxNameLength));
}

const juce::StringArray& RigLibrary::factoryOrder()
{
    static const juce::StringArray order { "di-starter",   "studio-di",   "punchy-fingers", "slap",
                                           "round-flats",  "funk-filter", "growl-filter",   "phone-ready" };
    return order;
}

juce::File RigLibrary::defaultDirectory()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel Bass")
        .getChildFile("Rigs");
}

juce::File RigLibrary::activeDirectory()
{
    const auto overridePath = juce::SystemStats::getEnvironmentVariable("UMBRIEL_BASS_RIGS", {});
    if (overridePath.isNotEmpty() && juce::File::isAbsolutePath(overridePath))
        return juce::File(overridePath);
    return defaultDirectory();
}

RigLibrary::RigLibrary(juce::File userDirectory) : directory(std::move(userDirectory)) {}

std::vector<RigLibrary::EmbeddedRig> RigLibrary::embeddedFactoryRigs()
{
    std::vector<EmbeddedRig> result;
    for (int i = 0; i < UmbrielRigData::namedResourceListSize; ++i)
    {
        const juce::String original = UmbrielRigData::originalFilenames[i];
        if (!original.endsWithIgnoreCase(".json"))
            continue;
        int size = 0;
        const char* data = UmbrielRigData::getNamedResource(UmbrielRigData::namedResourceList[i], size);
        if (data == nullptr || size <= 0)
            continue;
        result.push_back({ original.upToLastOccurrenceOf(".", false, false), juce::String::fromUTF8(data, size) });
    }
    return result;
}

// Factory rigs, parsed once (the embedded text never changes), in factoryOrder: each entry with its parse error
// (empty when it parsed).
const std::vector<std::pair<RigLibraryEntry, juce::String>>& RigLibrary::factoryEntries()
{
    static const auto parsed = []
    {
        std::vector<std::pair<RigLibraryEntry, juce::String>> entries;
        const auto embedded = embeddedFactoryRigs();
        for (const auto& slug : factoryOrder())
        {
            RigLibraryEntry entry;
            entry.id = factoryPrefix + slug;
            entry.factory = true;
            juce::String error = "not embedded";
            for (const auto& e : embedded)
                if (e.slug == slug)
                {
                    const auto r = entry.rig.parse(e.json);
                    error = r.wasOk() ? juce::String() : r.getErrorMessage();
                }
            entries.push_back({ entry, error });
        }
        return entries;
    }();
    return parsed;
}

std::vector<RigLibraryEntry> RigLibrary::list()
{
    skipped.clear();
    std::vector<RigLibraryEntry> result;
    for (const auto& [entry, error] : factoryEntries())
    {
        if (error.isNotEmpty())
            skipped.add(entry.id + ": " + error);
        else
            result.push_back(entry);
    }

    std::vector<RigLibraryEntry> user;
    for (const auto& f : directory.findChildFiles(juce::File::findFiles, false, "*.json"))
    {
        RigLibraryEntry entry;
        if (readUserRig(f, entry))
            user.push_back(entry);
        else
            skipped.add(f.getFileName());
    }
    std::sort(user.begin(), user.end(),
              [](const RigLibraryEntry& a, const RigLibraryEntry& b)
              {
                  const int byName = a.rig.name.compareNatural(b.rig.name, false);
                  return byName != 0 ? byName < 0 : a.id < b.id;
              });
    result.insert(result.end(), user.begin(), user.end());
    return result;
}

bool RigLibrary::readUserRig(const juce::File& file, RigLibraryEntry& out) const
{
    const auto stem = file.getFileNameWithoutExtension();
    if (stem.isEmpty() || safeFileStem(stem) != stem || !file.existsAsFile() || file.getSize() > maxFileBytes)
        return false;
    RigLibraryEntry entry;
    if (entry.rig.parse(file.loadFileAsString()).failed())
        return false;
    entry.rig.name = cleanName(entry.rig.name);
    if (entry.rig.name.isEmpty())
        entry.rig.name = stem;
    entry.id = userPrefix + stem;
    entry.file = file;
    out = std::move(entry);
    return true;
}

bool RigLibrary::find(const juce::String& id, RigLibraryEntry& out) const
{
    if (isFactoryId(id))
    {
        for (const auto& [entry, error] : factoryEntries())
            if (error.isEmpty() && entry.id == id)
            {
                out = entry;
                return true;
            }
        return false;
    }
    if (!isUserId(id))
        return false;
    const auto stem = id.fromFirstOccurrenceOf(userPrefix, false, false);
    if (stem.isEmpty() || safeFileStem(stem) != stem)
        return false; // never a path outside the folder
    return readUserRig(fileForStem(stem), out);
}

juce::String RigLibrary::safeFileStem(const juce::String& name)
{
    juce::String s;
    for (auto c : cleanName(name))
        s << (juce::String("<>:\"/\\|?*%").containsChar(c) || c < 0x20 ? juce::String("_") : juce::String::charToString(c));
    // No leading/trailing dots or spaces (Windows strips them; ".." would be the parent).
    s = s.trimCharactersAtStart(". ").trimCharactersAtEnd(". ");
    s = s.substring(0, maxNameLength).trimCharactersAtEnd(". ");
    if (s.isEmpty() || s.containsOnly("_"))
        return {};
    if (isReservedDeviceName(s))
        s = "_" + s;
    return s;
}

juce::String RigLibrary::userIdFor(const juce::String& name)
{
    const auto stem = safeFileStem(name);
    return stem.isEmpty() ? juce::String() : userPrefix + stem;
}

bool RigLibrary::userRigExists(const juce::String& name) const
{
    const auto stem = safeFileStem(name);
    return stem.isNotEmpty() && fileForStem(stem).existsAsFile();
}

juce::Result RigLibrary::saveUserRig(Rig rig, juce::String* newId)
{
    rig.name = cleanName(rig.name);
    const auto stem = safeFileStem(rig.name);
    if (stem.isEmpty())
        return juce::Result::fail("A rig needs a name");
    if (const auto r = writeAtomically(fileForStem(stem), rig.toJson()); r.failed())
        return r;
    if (newId != nullptr)
        *newId = userPrefix + stem;
    return juce::Result::ok();
}

juce::Result RigLibrary::deleteRig(const juce::String& id)
{
    if (isFactoryId(id))
        return juce::Result::fail("Factory rigs can't be deleted");
    RigLibraryEntry entry;
    if (!find(id, entry))
        return juce::Result::fail("No such rig");
    if (!entry.file.deleteFile())
        return juce::Result::fail("Couldn't delete " + entry.file.getFileName());
    return juce::Result::ok();
}

juce::Result RigLibrary::writeAtomically(const juce::File& target, const juce::String& text)
{
    if (const auto r = directory.createDirectory(); r.failed())
        return r;
    const auto temp = target.getSiblingFile(target.getFileName() + ".tmp-" + juce::Uuid().toString().substring(0, 8));
    bool written = false;
    {
        juce::FileOutputStream out(temp);
        if (out.openedOk() && out.writeText(text, false, false, "\n"))
        {
            out.flush();
            written = out.getStatus().wasOk();
        }
    }
    if (written && beforeCommitForTesting && !beforeCommitForTesting(temp))
        written = false;
    if (!written || !temp.replaceFileIn(target))
    {
        temp.deleteFile();
        return juce::Result::fail("Couldn't write " + target.getFileName());
    }
    return juce::Result::ok();
}
} // namespace umbriel::state
