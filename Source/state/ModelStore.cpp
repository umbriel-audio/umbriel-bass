// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ModelStore.h"

#include <filesystem>
#include <system_error>

#include <juce_cryptography/juce_cryptography.h>

namespace umbriel::state
{
namespace
{
const juce::Identifier formatId { "format" };
const juce::Identifier versionId { "version" };
const juce::Identifier modelsId { "models" };
const juce::Identifier nameId { "name" };
const juce::Identifier sourceId { "source" };
const juce::Identifier extId { "ext" };
const juce::Identifier importedId { "imported" };
constexpr const char* indexFormat = "umbriel-bass-model-index";
constexpr const char* indexFileName = "index.json";
// An index this large isn't ours (or is damaged); it is ignored rather than parsed.
constexpr juce::int64 maxIndexBytes = 4 * 1024 * 1024;

constexpr const char* sourceMarkerExtension = ".source";
// A marker longer than this isn't ours; it still marks the entry as not local.
constexpr juce::int64 maxMarkerBytes = 256;

std::filesystem::path fsPath(const juce::File& file)
{
#if JUCE_WINDOWS
    return std::filesystem::path(file.getFullPathName().toWideCharPointer());
#else
    // The native narrow encoding (UTF-8): converting from wchar_t would go through the "C" locale and throw on any
    // non-ASCII character in the path.
    return std::filesystem::path(file.getFullPathName().toRawUTF8());
#endif
}

// Sources are kept as written (a newer build may know more); only an empty one means local.
juce::String sourceOrLocal(const juce::String& source)
{
    return source.isNotEmpty() ? source : juce::String(sources::local);
}
} // namespace

juce::File ModelStore::platformRoot()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel Bass")
        .getChildFile("models");
}

juce::File ModelStore::defaultRoot()
{
    const auto overridePath = juce::SystemStats::getEnvironmentVariable("UMBRIEL_BASS_MODEL_STORE", {});
    if (overridePath.isNotEmpty() && juce::File::isAbsolutePath(overridePath))
        return juce::File(overridePath);
    return platformRoot();
}

ModelStore::ModelStore(const juce::File& rootToUse) : root(rootToUse) {}

void ModelStore::setRoot(const juce::File& newRoot)
{
    const std::lock_guard<std::mutex> guard(mutex);
    root = newRoot;
}

juce::File ModelStore::getRoot() const
{
    const std::lock_guard<std::mutex> guard(mutex);
    return root;
}

bool ModelStore::isValidSha256(const juce::String& text)
{
    return text.length() == 64 && text.containsOnly("0123456789abcdef");
}

juce::String ModelStore::normalisedExtension(const juce::String& extensionOrFileName)
{
    const auto lower = extensionOrFileName.toLowerCase();
    if (lower.endsWith(".nam"))
        return ".nam";
    if (lower.endsWith(".wav"))
        return ".wav";
    return {};
}

juce::String ModelStore::hashBytes(const juce::MemoryBlock& bytes)
{
    return juce::SHA256(bytes).toHexString();
}

juce::String ModelStore::hashFile(const juce::File& file)
{
    const auto size = file.getSize();
    if (!file.existsAsFile() || size <= 0 || size > maxFileBytes)
        return {};
    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes) || (juce::int64) bytes.getSize() != size)
        return {};
    return hashBytes(bytes);
}

ModelStore::ImportResult ModelStore::importFile(const juce::File& file, const juce::String& source)
{
    ImportResult result;
    const auto extension = normalisedExtension(file.getFileExtension());
    if (extension.isEmpty())
    {
        result.error = "Only .nam captures and .wav IRs can be stored";
        return result;
    }
    const auto size = file.getSize();
    if (!file.existsAsFile() || size <= 0)
    {
        result.error = "The file is missing or empty";
        return result;
    }
    if (size > maxFileBytes)
    {
        result.error = "The file is too large to store";
        return result;
    }
    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes) || (juce::int64) bytes.getSize() != size)
    {
        result.error = "The file couldn't be read";
        return result;
    }
    return store(bytes, hashBytes(bytes), extension, file.getFileName(), source);
}

ModelStore::ImportResult ModelStore::importBytes(const juce::MemoryBlock& bytes, const juce::String& extension,
                                                 const juce::String& originalName, const juce::String& source,
                                                 const juce::String& expectedSha256)
{
    ImportResult result;
    const auto ext = normalisedExtension(extension);
    if (ext.isEmpty())
        result.error = "Only .nam captures and .wav IRs can be stored";
    else if (bytes.isEmpty() || (juce::int64) bytes.getSize() > maxFileBytes)
        result.error = "The data is empty or too large to store";
    if (!result.ok())
        return result;

    const auto sha = hashBytes(bytes);
    if (expectedSha256.isNotEmpty() && sha != expectedSha256)
    {
        result.error = "The data doesn't match its fingerprint";
        return result;
    }
    return store(bytes, sha, ext, originalName, source);
}

ModelStore::ImportResult ModelStore::store(const juce::MemoryBlock& bytes, const juce::String& sha256,
                                           const juce::String& extension, const juce::String& originalName,
                                           const juce::String& source)
{
    if (importHook)
        importHook();

    const std::lock_guard<std::mutex> guard(mutex);
    ImportResult result;
    result.sha256 = sha256;

    // Re-checked after a failed create: another thread or process may have created it in between ("already exists").
    if (!root.isDirectory() && !root.createDirectory() && !root.isDirectory())
    {
        result.error = "The model store folder couldn't be created";
        return result;
    }

    // Temporary files a crashed import left behind; an hour is far longer than any import in flight.
    for (const auto& leftover : juce::RangedDirectoryIterator(root, false, ".import-*.part", juce::File::findFiles))
        if (leftover.getModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::hours(1.0))
            leftover.getFile().deleteFile();

    if (const auto existing = findLocked(sha256); existing != juce::File())
    {
        result.file = existing;
        result.wasAlreadyStored = true;
    }
    else
    {
        const auto target = root.getChildFile(sha256 + extension);
        if (!writeAtomically(target, bytes.getData(), bytes.getSize()))
        {
            result.error = "The model couldn't be copied into the store";
            return result;
        }
        result.file = target;
    }

    // A non-local source goes into its marker file first: that, not the index, is what keeps it from being embedded.
    const auto requested = sourceOrLocal(source);
    if (requested != sources::local)
        markSourceLocked(sha256, requested);
    const auto marked = markedSourceLocked(sha256);

    // Informational index: first name and import time win; a non-local source replaces a local one.
    auto index = readIndexLocked();
    auto* models = index.getDynamicObject()->getProperty(modelsId).getDynamicObject();
    auto* entry = models->getProperty(sha256).getDynamicObject();
    const auto recorded = marked.isNotEmpty() ? marked : requested;
    bool changed = false;
    if (entry == nullptr)
    {
        entry = new juce::DynamicObject();
        entry->setProperty(nameId, originalName);
        entry->setProperty(sourceId, recorded);
        entry->setProperty(extId, result.file.getFileExtension());
        entry->setProperty(importedId, juce::Time::getCurrentTime().toISO8601(true));
        models->setProperty(sha256, juce::var(entry));
        changed = true;
    }
    else if (recorded != sources::local && entry->getProperty(sourceId).toString() != recorded)
    {
        entry->setProperty(sourceId, recorded);
        changed = true;
    }
    if (changed)
        writeIndexLocked(index); // best effort: the entry itself is already safe
    result.source = marked.isNotEmpty() ? marked : sourceOrLocal(entry->getProperty(sourceId).toString());
    return result;
}

juce::String ModelStore::markedSourceLocked(const juce::String& sha256) const
{
    const auto marker = root.getChildFile(sha256 + sourceMarkerExtension);
    if (!marker.existsAsFile())
        return {};
    const auto text = marker.getSize() <= maxMarkerBytes ? marker.loadFileAsString().trim() : juce::String();
    // Unreadable or empty still means "not local": the marker exists only for non-local sources.
    return text.isNotEmpty() && text != sources::local ? text : juce::String(sources::tone3000);
}

void ModelStore::markSourceLocked(const juce::String& sha256, const juce::String& source)
{
    // Written once; TONE3000 replaces another non-local source (the one this build knows), nothing replaces it.
    const auto existing = markedSourceLocked(sha256);
    if (existing == source || existing == sources::tone3000)
        return;
    const auto utf8 = source.toUTF8();
    const bool savedFlag = failBeforeRename;
    failBeforeRename = false; // the test seam targets model entries
    writeAtomically(root.getChildFile(sha256 + sourceMarkerExtension), utf8.getAddress(), utf8.sizeInBytes() - 1);
    failBeforeRename = savedFlag;
}

juce::File ModelStore::find(const juce::String& sha256)
{
    const std::lock_guard<std::mutex> guard(mutex);
    return findLocked(sha256);
}

juce::File ModelStore::findLocked(const juce::String& sha256)
{
    if (!isValidSha256(sha256))
        return {};
    for (const auto* extension : { ".nam", ".wav" })
    {
        const auto candidate = root.getChildFile(sha256 + extension);
        if (candidate.existsAsFile() && hashFile(candidate) == sha256)
            return candidate;
    }
    return {};
}

ModelStore::Info ModelStore::info(const juce::String& sha256)
{
    const std::lock_guard<std::mutex> guard(mutex);
    Info result;
    if (!isValidSha256(sha256))
        return result;
    result.source = markedSourceLocked(sha256);
    const auto entry = readIndexLocked()[modelsId][juce::Identifier(sha256)];
    if (entry.getDynamicObject() == nullptr)
        return result;
    result.originalName = entry[nameId].toString();
    if (result.source.isEmpty())
        result.source = sourceOrLocal(entry[sourceId].toString());
    result.extension = normalisedExtension(entry[extId].toString());
    result.imported = juce::Time::fromISO8601(entry[importedId].toString());
    return result;
}

bool ModelStore::writeAtomically(const juce::File& target, const void* data, size_t size)
{
    // Written beside the target (same volume, so the rename can't turn into a copy), under a name find() never
    // looks at, then renamed over it in one step.
    const auto temp = target.getSiblingFile(".import-" + juce::Uuid().toDashedString() + ".part");
    {
        juce::FileOutputStream out(temp);
        if (!out.openedOk() || !out.write(data, size))
        {
            out.flush();
            temp.deleteFile();
            return false;
        }
        out.flush();
        if (out.getStatus().failed())
        {
            temp.deleteFile();
            return false;
        }
    }

    if (failBeforeRename)
    {
        failBeforeRename = false; // a simulated crash: nothing is cleaned up
        return false;
    }

    std::error_code error;
    std::filesystem::rename(fsPath(temp), fsPath(target), error); // replaces an existing target atomically
    if (error)
    {
        temp.deleteFile();
        return false;
    }
    return true;
}

juce::var ModelStore::readIndexLocked() const
{
    // Anything unreadable becomes an empty index: it only carries display information.
    const auto file = root.getChildFile(indexFileName);
    juce::var parsed;
    if (file.existsAsFile() && file.getSize() <= maxIndexBytes)
        if (juce::JSON::parse(file.loadFileAsString(), parsed).failed())
            parsed = juce::var();

    auto* object = parsed.getDynamicObject();
    if (object == nullptr || object->getProperty(formatId).toString() != indexFormat)
    {
        parsed = juce::var(new juce::DynamicObject());
        object = parsed.getDynamicObject();
        object->setProperty(formatId, indexFormat);
        object->setProperty(versionId, 1);
    }
    if (object->getProperty(modelsId).getDynamicObject() == nullptr)
        object->setProperty(modelsId, juce::var(new juce::DynamicObject()));
    return parsed;
}

void ModelStore::writeIndexLocked(const juce::var& index)
{
    const auto text = juce::JSON::toString(index, juce::JSON::FormatOptions().withSpacing(juce::JSON::Spacing::multiLine));
    const auto utf8 = text.toUTF8();
    const bool savedFlag = failBeforeRename;
    failBeforeRename = false; // the test seam targets model entries, not the index
    writeAtomically(root.getChildFile(indexFileName), utf8.getAddress(), utf8.sizeInBytes() - 1);
    failBeforeRename = savedFlag;
}
} // namespace umbriel::state
