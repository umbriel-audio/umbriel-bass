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
const juce::Identifier sourceId { "source" };
const juce::Identifier embedModelsId { "embedModels" };
const juce::Identifier embeddedType { "Embedded" };
const juce::Identifier extId { "ext" };
const juce::Identifier dataId { "data" };
const juce::Identifier alignmentType { "Alignment" }; // N13
const juce::Identifier toneIdId { "toneId" };   // N22
const juce::Identifier modelIdId { "modelId" }; // N22

// N22: a TONE3000 id as saved (decimal digits); anything else reads as 0 (not from TONE3000).
juce::int64 readTone3000Id(const juce::ValueTree& tree, const juce::Identifier& id)
{
    const auto text = tree.getProperty(id).toString().trim();
    return text.isNotEmpty() && text.length() < 19 && text.containsOnly("0123456789") ? text.getLargeIntValue() : 0;
}

const juce::Identifier& loadedPathId(int slot) { return slot == ampSlot ? modelPathId : irPathId; }

bool playsFromReference(SlotStatus status) { return status == SlotStatus::loaded || status == SlotStatus::changed; }

// The extension an embedded model is stored under: from its file name, else the slot's usual kind.
juce::String embeddedExtensionFor(int slot, const ModelReference& reference)
{
    auto ext = ModelStore::normalisedExtension(reference.fileHint);
    if (ext.isEmpty())
        ext = ModelStore::normalisedExtension(reference.path);
    return ext.isNotEmpty() ? ext : juce::String(slot == ampSlot ? ".nam" : ".wav");
}

// Bytes embedded under a slot, if they are within the budget, decode cleanly and match the slot's hash; the
// source check is the caller's.
juce::MemoryBlock readEmbedded(const juce::ValueTree& slotTree, const ModelReference& reference, size_t budget)
{
    const auto embedded = slotTree.getChildWithName(embeddedType);
    if (!embedded.isValid() || !ModelStore::isValidSha256(reference.sha256)
        || embedded.getProperty(sha256Id).toString() != reference.sha256)
        return {};
    const auto text = embedded.getProperty(dataId).toString();
    // Checked before decoding: base64 is 4 characters per 3 bytes.
    if (text.isEmpty() || (juce::uint64) text.length() > ((juce::uint64) budget + 2) / 3 * 4)
        return {};
    juce::MemoryOutputStream decoded;
    if (!juce::Base64::convertFromBase64(decoded, text) || decoded.getDataSize() == 0 || decoded.getDataSize() > budget)
        return {};
    auto bytes = decoded.getMemoryBlock();
    if (ModelStore::hashBytes(bytes) != reference.sha256)
        return {};
    return bytes;
}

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
    if (!reference.isEmpty())
        tree.setProperty(sourceId, reference.source, nullptr);
    if (reference.toneId > 0) // N22
        tree.setProperty(toneIdId, juce::String(reference.toneId), nullptr);
    if (reference.modelId > 0)
        tree.setProperty(modelIdId, juce::String(reference.modelId), nullptr);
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

std::array<bool, numSlots> slotsToEmbed(const std::array<SlotReference, numSlots>& slots, const EmbeddedModels& embedding)
{
    std::array<bool, numSlots> result {};
    if (!embedding.enabled)
        return result;
    size_t total = 0;
    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto& entry = slots[(size_t) slot];
        const auto& bytes = embedding.bytes[(size_t) slot];
        // Only the player's own files: a TONE3000 model (or any source this build doesn't know) is never embedded.
        if (!playsFromReference(entry.status) || entry.reference.source != sources::local || bytes.isEmpty()
            || !ModelStore::isValidSha256(entry.reference.sha256) || bytes.getSize() > embedding.capBytes - total
            || ModelStore::hashBytes(bytes) != entry.reference.sha256)
            continue;
        total += bytes.getSize();
        result[(size_t) slot] = true;
    }
    return result;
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

Session readSession(const juce::ValueTree& tree, size_t embedCapBytes)
{
    Session session;
    session.loadedSchemaVersion = schemaVersionOf(tree);
    session.embedModels = (bool) tree.getProperty(embedModelsId, false);
    // N13: the fitted phase correction, kept verbatim (the engine checks it when it reads it back).
    session.alignment = tree.getChildWithName(alignmentType).getProperty(dataId).toString();
    size_t embeddedTotal = 0;
    bool modeSaved = false;

    for (const auto& child : tree)
    {
        if (child.hasType(paramType))
        {
            const auto id = child.getProperty(idId).toString();
            for (size_t i = 0; i < params::registry.size(); ++i)
                if (id == params::registry[i].id && child.hasProperty(valueId))
                {
                    session.params[i] = params::sanitise(params::registry[i], (double) child.getProperty(valueId));
                    modeSaved |= id == params::mode;
                }
        }
        else if (child.hasType(slotType))
        {
            const auto name = child.getProperty(nameId).toString();
            for (int slot = 0; slot < numSlots; ++slot)
            {
                if (name != slotName(slot))
                    continue;
                auto& reference = session.slots[(size_t) slot];
                reference = { child.getProperty(pathId).toString(), child.getProperty(sha256Id).toString(),
                              child.getProperty(fileHintId).toString() };
                if (const auto source = child.getProperty(sourceId).toString(); source.isNotEmpty())
                    reference.source = source;
                reference.toneId = readTone3000Id(child, toneIdId); // N22
                reference.modelId = readTone3000Id(child, modelIdId);

                // This build always writes modelPath/irPath equal to mirroredPath. A difference means an older
                // build loaded or cleared the slot and re-saved the rest of the tree as it found it.
                const auto loadedPath = tree.getProperty(loadedPathId(slot)).toString();
                if (child.hasProperty(mirroredPathId) && tree.hasProperty(loadedPathId(slot))
                    && loadedPath != child.getProperty(mirroredPathId).toString())
                    reference = pathOnlyReference(loadedPath);

                // Never a TONE3000 model's bytes, even if a crafted session carries them.
                if (reference.source == sources::local && embeddedTotal < embedCapBytes)
                {
                    auto bytes = readEmbedded(child, reference, embedCapBytes - embeddedTotal);
                    embeddedTotal += bytes.getSize();
                    session.embeddedExtension[(size_t) slot] = bytes.isEmpty() ? juce::String()
                                                                               : embeddedExtensionFor(slot, reference);
                    session.embedded[(size_t) slot] = std::move(bytes);
                }
            }
        }
    }

    // Sessions from before Mode (N11b) played a loaded capture as a split and nothing else as the DI: they reopen in
    // that mode (Split with an amp-slot reference, even a missing one; DI without), not in Init's DI.
    if (!modeSaved)
        session.params[(size_t) params::indexOf(params::mode)] =
            (float) (session.slots[ampSlot].isEmpty() ? params::modeDi : params::modeSplit);
    return session;
}

juce::ValueTree writeSession(const ParamValues& values, const std::array<SlotReference, numSlots>& slots,
                             const EmbeddedModels& embedding, const juce::String& alignment)
{
    juce::ValueTree tree(rootType);
    tree.setProperty(schemaVersionId, currentSchemaVersion, nullptr);
    tree.setProperty(embedModelsId, embedding.enabled, nullptr);
    std::array<juce::String, numSlots> loadedPaths;
    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto& entry = slots[(size_t) slot];
        loadedPaths[(size_t) slot] = playsFromReference(entry.status) ? entry.reference.path : juce::String();
        tree.setProperty(loadedPathId(slot), loadedPaths[(size_t) slot], nullptr);
    }

    for (size_t i = 0; i < params::registry.size(); ++i)
    {
        juce::ValueTree param(paramType);
        param.setProperty(idId, params::registry[i].id, nullptr);
        param.setProperty(valueId, values[i], nullptr);
        tree.appendChild(param, nullptr);
    }
    const auto embed = slotsToEmbed(slots, embedding);
    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto& reference = slots[(size_t) slot].reference;
        auto child = slotTree(slot, reference, loadedPaths[(size_t) slot]);
        if (embed[(size_t) slot])
        {
            const auto& bytes = embedding.bytes[(size_t) slot];
            juce::ValueTree embedded(embeddedType);
            embedded.setProperty(sha256Id, reference.sha256, nullptr);
            embedded.setProperty(extId, embeddedExtensionFor(slot, reference), nullptr);
            embedded.setProperty(dataId, juce::Base64::toBase64(bytes.getData(), bytes.getSize()), nullptr);
            child.appendChild(embedded, nullptr);
        }
        tree.appendChild(child, nullptr);
    }
    if (alignment.isNotEmpty())
    {
        juce::ValueTree child(alignmentType);
        child.setProperty(dataId, alignment, nullptr);
        tree.appendChild(child, nullptr);
    }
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

void SlotReferences::remember(int slot, const SlotReference& reference, const void* installed,
                              const juce::File& installedFile, const juce::String& installedSha256)
{
    const std::lock_guard<std::mutex> guard(mutex);
    entries[(size_t) slot] = { reference, installed,
                               installed != nullptr ? installedFile.getFullPathName() : juce::String(),
                               installed != nullptr ? installedSha256 : juce::String() };
}

SlotReference SlotReferences::resolve(int slot, const void* installed, const juce::File& installedFile)
{
    const std::lock_guard<std::mutex> guard(mutex);
    auto& entry = entries[(size_t) slot];
    // The installed file is compared too, so a new model that happens to reuse a freed one's address isn't
    // mistaken for it. It is the file actually loaded, which for a store copy differs from the reference's path.
    if (entry.installed != installed || (installed != nullptr && entry.installedPath != installedFile.getFullPathName()))
    {
        entry.installed = installed;
        entry.installedPath = installed != nullptr ? installedFile.getFullPathName() : juce::String();
        entry.reference = installed == nullptr ? SlotReference {}
                                               : SlotReference { ModelReference::fromFile(installedFile),
                                                                 SlotStatus::loaded, ModelOrigin::path, {} };
        if (installed != nullptr && entry.reference.reference.isEmpty())
            entry.reference.reference = { installedFile.getFullPathName(), {}, installedFile.getFileName() };
        entry.installedSha256 = entry.reference.reference.sha256;
    }
    return entry.reference;
}

bool SlotReferences::carryOver(int slot, const void* previous, const void* installed, const juce::File& installedFile,
                               const juce::String& installedSha256)
{
    const std::lock_guard<std::mutex> guard(mutex);
    auto& entry = entries[(size_t) slot];
    // Only if the entry describes what played until now and the file still holds those exact bytes: a file
    // overwritten since it was loaded is a different model, whatever its path.
    if (previous == nullptr || entry.installed != previous || entry.installedSha256.isEmpty()
        || entry.installedSha256 != installedSha256)
    {
        entry = {};
        return false;
    }
    entry.installed = installed;
    entry.installedPath = installedFile.getFullPathName();
    return true;
}

SlotReference SlotReferences::peek(int slot)
{
    const std::lock_guard<std::mutex> guard(mutex);
    return entries[(size_t) slot].reference;
}

void SlotReferences::forget(int slot)
{
    const std::lock_guard<std::mutex> guard(mutex);
    entries[(size_t) slot] = {};
}
} // namespace umbriel::state
