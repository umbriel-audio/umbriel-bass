// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SessionState.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_cryptography/juce_cryptography.h>

namespace umbriel::state
{
namespace
{
const juce::Identifier idId { "id" };
const juce::Identifier valueId { "value" };
const juce::Identifier nameId { "name" };
const juce::Identifier pathId { "path" };
const juce::Identifier sha256Id { "sha256" };
const juce::Identifier fileHintId { "fileHint" };
const juce::Identifier mirroredPathId { "mirroredPath" };

const juce::Identifier& loadedPathId(int slot) { return slot == ampSlot ? modelPathId : irPathId; }

// What schema 0 knows about a slot: just the path of the loaded file.
ModelReference pathOnlyReference(const juce::String& path)
{
    if (path.isEmpty())
        return {};
    return { path, {}, fileNameOfSavedPath(path) };
}

juce::ValueTree slotTree(int slot, const ModelReference& reference, const juce::String& mirroredPath)
{
    juce::ValueTree tree(slotType);
    tree.setProperty(nameId, slotName(slot), nullptr);
    tree.setProperty(pathId, reference.path, nullptr);
    tree.setProperty(sha256Id, reference.sha256, nullptr);
    tree.setProperty(fileHintId, reference.fileHint, nullptr);
    tree.setProperty(mirroredPathId, mirroredPath, nullptr);
    return tree;
}
} // namespace

ModelReference ModelReference::fromFile(const juce::File& file)
{
    if (!file.existsAsFile())
        return {};
    return { file.getFullPathName(), juce::SHA256(file).toHexString(), file.getFileName() };
}

juce::String fileNameOfSavedPath(const juce::String& path)
{
    const juce::String separators("/\\");
    const auto isSeparator = [&separators](juce::juce_wchar c) { return c != 0 && separators.containsChar(c); };
    const auto isDriveLetter = [](juce::juce_wchar c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };

    auto rest = path;
    if (rest.length() >= 2 && isDriveLetter(rest[0]) && rest[1] == ':')
    {
        rest = rest.substring(2); // "C:\a.nam", or the drive-relative "C:a.nam"
    }
    else if (rest.length() >= 2 && isSeparator(rest[0]) && isSeparator(rest[1]))
    {
        // UNC ("\\server\share\a.nam", also "\\?\C:\a.nam"): the server and share are the root, not names.
        for (int part = 0; part < 2; ++part)
        {
            rest = rest.trimCharactersAtStart(separators);
            const auto end = rest.indexOfAnyOf(separators);
            rest = end < 0 ? juce::String() : rest.substring(end);
        }
    }
    rest = rest.trimCharactersAtEnd(separators);
    return rest.substring(rest.lastIndexOfAnyOf(separators) + 1);
}

const char* slotName(int slot)
{
    return slot == ampSlot ? "amp" : "cab";
}

ParamValues defaultParamValues()
{
    ParamValues values {};
    for (size_t i = 0; i < params::registry.size(); ++i)
        values[i] = params::registry[i].defaultValue;
    return values;
}

int schemaVersionOf(const juce::ValueTree& tree)
{
    return juce::jmax(0, (int) tree.getProperty(schemaVersionId, 0));
}

juce::ValueTree migrate_v0_to_v1(juce::ValueTree tree)
{
    // Schema 0 saved the path of each loaded model and nothing else about it.
    for (int i = tree.getNumChildren(); --i >= 0;)
        if (tree.getChild(i).hasType(slotType))
            tree.removeChild(i, nullptr);

    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto path = tree.getProperty(loadedPathId(slot)).toString();
        tree.appendChild(slotTree(slot, pathOnlyReference(path), path), nullptr);
    }
    tree.setProperty(schemaVersionId, 1, nullptr);
    return tree;
}

juce::ValueTree migrateToCurrent(juce::ValueTree tree)
{
    if (schemaVersionOf(tree) < 1)
        tree = migrate_v0_to_v1(std::move(tree));
    // Next: if (schemaVersionOf(tree) < 2) tree = migrate_v1_to_v2(std::move(tree));
    return tree;
}

Session readSession(const juce::ValueTree& tree)
{
    Session session;
    session.loadedSchemaVersion = schemaVersionOf(tree);

    for (const auto& child : tree)
    {
        if (child.hasType(paramType))
        {
            const auto id = child.getProperty(idId).toString();
            for (size_t i = 0; i < params::registry.size(); ++i)
                if (id == params::registry[i].id && child.hasProperty(valueId))
                    session.params[i] = params::sanitise(params::registry[i], (double) child.getProperty(valueId));
        }
        else if (child.hasType(slotType))
        {
            const auto name = child.getProperty(nameId).toString();
            for (int slot = 0; slot < numSlots; ++slot)
            {
                if (name != slotName(slot))
                    continue;
                session.slots[(size_t) slot] = { child.getProperty(pathId).toString(),
                                                 child.getProperty(sha256Id).toString(),
                                                 child.getProperty(fileHintId).toString() };

                // This build always writes modelPath/irPath equal to mirroredPath. A difference means an older
                // build loaded or cleared the slot and re-saved the rest of the tree as it found it.
                const auto loadedPath = tree.getProperty(loadedPathId(slot)).toString();
                if (child.hasProperty(mirroredPathId) && tree.hasProperty(loadedPathId(slot))
                    && loadedPath != child.getProperty(mirroredPathId).toString())
                    session.slots[(size_t) slot] = pathOnlyReference(loadedPath);
            }
        }
    }
    return session;
}

juce::ValueTree writeSession(const ParamValues& values, const std::array<SlotReference, numSlots>& slots)
{
    juce::ValueTree tree(rootType);
    tree.setProperty(schemaVersionId, currentSchemaVersion, nullptr);
    std::array<juce::String, numSlots> loadedPaths;
    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto& entry = slots[(size_t) slot];
        loadedPaths[(size_t) slot] = entry.status == SlotStatus::loaded ? entry.reference.path : juce::String();
        tree.setProperty(loadedPathId(slot), loadedPaths[(size_t) slot], nullptr);
    }

    for (size_t i = 0; i < params::registry.size(); ++i)
    {
        juce::ValueTree param(paramType);
        param.setProperty(idId, params::registry[i].id, nullptr);
        param.setProperty(valueId, values[i], nullptr);
        tree.appendChild(param, nullptr);
    }
    for (int slot = 0; slot < numSlots; ++slot)
        tree.appendChild(slotTree(slot, slots[(size_t) slot].reference, loadedPaths[(size_t) slot]), nullptr);
    return tree;
}

juce::ValueTree parseBlob(const void* data, int sizeInBytes)
{
    // The layout AudioProcessor::copyXmlToBinary() writes: magic, UTF-8 length, text, terminator. JUCE's
    // getXmlFromBinary() parses whatever part of the text is present, and its XML parser accepts a document cut
    // off after the root's opening tag, which would reset every setting to its default. So check the length and
    // that the document is complete before parsing.
    constexpr juce::uint32 magicXmlNumber = 0x21324356;
    if (data == nullptr || sizeInBytes <= 8 || juce::ByteOrder::littleEndianInt(data) != magicXmlNumber)
        return {};
    const auto declaredLength = (juce::int64) juce::ByteOrder::littleEndianInt(juce::addBytesToPointer(data, 4));
    if (declaredLength <= 0 || declaredLength > (juce::int64) sizeInBytes - 8)
        return {};

    const auto text = juce::String::fromUTF8(static_cast<const char*>(data) + 8, (int) declaredLength);
    // Every state this plugin has written has a closing root tag (the root always holds PARAM children).
    if (!text.trimEnd().endsWith("</" + rootType.toString() + ">"))
        return {};
    const auto xml = juce::parseXML(text);
    if (xml == nullptr || !xml->hasTagName(rootType.toString()))
        return {};
    return juce::ValueTree::fromXml(*xml);
}

void writeBlob(const juce::ValueTree& tree, juce::MemoryBlock& destData)
{
    if (const auto xml = tree.createXml())
        juce::AudioProcessor::copyXmlToBinary(*xml, destData);
}

bool readBlob(const void* data, int sizeInBytes, Session& result)
{
    const auto tree = parseBlob(data, sizeInBytes);
    if (!tree.isValid())
        return false;
    result = readSession(migrateToCurrent(tree));
    return true;
}

void SlotReferences::remember(int slot, const SlotReference& reference, const void* installed)
{
    const std::lock_guard<std::mutex> guard(mutex);
    entries[(size_t) slot] = { reference, installed };
}

SlotReference SlotReferences::resolve(int slot, const void* installed, const juce::File& installedFile)
{
    const std::lock_guard<std::mutex> guard(mutex);
    auto& entry = entries[(size_t) slot];
    if (entry.installed != installed || (installed != nullptr && entry.reference.reference.path != installedFile.getFullPathName()))
    {
        entry.installed = installed;
        entry.reference = installed == nullptr
                              ? SlotReference {}
                              : SlotReference { ModelReference::fromFile(installedFile), SlotStatus::loaded };
        if (installed != nullptr && entry.reference.reference.isEmpty())
            entry.reference.reference = { installedFile.getFullPathName(), {}, installedFile.getFileName() };
    }
    return entry.reference;
}

void SlotReferences::forget(int slot)
{
    const std::lock_guard<std::mutex> guard(mutex);
    entries[(size_t) slot] = {};
}
} // namespace umbriel::state
