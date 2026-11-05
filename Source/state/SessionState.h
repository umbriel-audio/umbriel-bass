// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <mutex>

#include <juce_data_structures/juce_data_structures.h>

#include "ModelStore.h"
#include "ParamIds.h"

// Session state (what a host saves in a project). Message thread / host state thread only: everything here
// allocates, parses or reads files.
//
// The blob is JUCE's binary-XML wrapper around a ValueTree. Schema history:
//   0  (pre-v1 builds): <UmbrielBass modelPath irPath> + APVTS <PARAM id value/> children.
//   1: adds schemaVersion and <Slot name="amp|cab" path sha256 fileHint mirroredPath/> children. modelPath/irPath
//      are still written (the paths of the models actually loaded) so that older builds can open newer sessions.
//      An older build keeps the whole tree but re-saves only modelPath/irPath, so each Slot records the value
//      written beside it (mirroredPath); when they differ, an older build changed the slot and its path wins.
//      Optional additions (N16), which earlier schema-1 builds ignore, so the version stays 1: Slot `source`
//      ("local" | "tone3000"; absent = local), root `embedModels` (0/1) and, when embedding is on, a Slot child
//      <Embedded sha256 ext data/> holding a user-local model's bytes (base64). Embedded bytes are only used if
//      they hash to the slot's sha256, so a slot an older build changed never picks up stale bytes.
//      N22 adds optional Slot `toneId` and `modelId` (TONE3000 ids, written only when non-zero; absent = 0).
//      N13 adds an optional root child <Alignment data/>: the fitted phase correction in use (an opaque, versioned
//      string from engine::autoalign::serialise()). Older builds ignore it; without it the capture is measured on load.
// Each schema change adds a migrate_vN_to_vN+1() and a fixture in Tests/fixtures/state/.
// Parameters a session doesn't carry take their defaults, with one exception: a session without "mode" (saved before
// N11b) gets Split if it refers to a capture (that's how it played) and DI if not (readSession()).
namespace umbriel::state
{
inline constexpr int currentSchemaVersion = 1;

inline const juce::Identifier rootType { "UmbrielBass" };
inline const juce::Identifier schemaVersionId { "schemaVersion" };
inline const juce::Identifier modelPathId { "modelPath" };
inline const juce::Identifier irPathId { "irPath" };
inline const juce::Identifier paramType { "PARAM" };
inline const juce::Identifier slotType { "Slot" };

// A reference to a model or IR file: the absolute path it was loaded from, the SHA-256 of its contents, its file
// name and where it came from. The hash finds the file in the model store (state/ModelStore.h) when the path no
// longer holds it. A rig's reference has a hash and no path.
struct ModelReference
{
    juce::String path, sha256, fileHint;
    juce::String source = sources::local; // sources::local or sources::tone3000 (unknown values are kept)
    // N22: the TONE3000 tone and model a downloaded file came from (0 = not from TONE3000). Saved only when non-zero,
    // so older sessions and local files read and write exactly as before; they let a missing model be re-downloaded.
    juce::int64 toneId = 0, modelId = 0;

    bool isEmpty() const { return path.isEmpty() && sha256.isEmpty(); }
    bool operator==(const ModelReference&) const = default;

    // Hashes the file; an empty reference if it can't be read.
    static ModelReference fromFile(const juce::File& file);
};

// The file name at the end of a saved path, whichever OS saved it: splits on both '/' and '\', ignores trailing
// separators, and a bare drive ("C:\"), UNC share ("\\server\share") or root gives an empty name. juce::File only
// splits on the host's separator, so a session saved on Windows would lose its names on macOS/Linux.
// (A POSIX file name containing '\' is split too; such a name can't be opened on Windows anyway.)
juce::String fileNameOfSavedPath(const juce::String& path);

enum class SlotStatus
{
    empty,   // nothing referenced
    loaded,  // referenced and playing
    missing, // referenced file not found (at its path or in the store): the reference is kept and re-saved, the
             // chain plays without it (DI)
    failed,  // file found but didn't load: handled like missing
    changed  // the file at the path no longer matches the saved hash and the store has no copy of the original:
             // the file at the path plays, and the saved reference (with the original hash) is re-saved unchanged
             // until the player relinks, so a mismatch is never silently accepted as a match
};

// Where the bytes that play came from.
enum class ModelOrigin
{
    none,  // nothing plays
    path,  // the referenced path (or the file the player just loaded)
    store  // the model store's copy (the path is missing or holds a different file), possibly extracted from
           // bytes embedded in the session
};

struct SlotReference
{
    ModelReference reference;
    SlotStatus status = SlotStatus::empty;
    ModelOrigin origin = ModelOrigin::none;
    juce::String error; // why a failed slot didn't load

    bool operator==(const SlotReference&) const = default;
};

enum SlotIndex
{
    ampSlot,
    cabSlot,
    numSlots
};

const char* slotName(int slot);

using ParamValues = std::array<float, params::registry.size()>; // physical units, in registry order

ParamValues defaultParamValues();

// Embedding (opt-in, per session): the most model bytes one session carries, all slots together. Any single file
// the loader accepts fits; a slot that would exceed what's left is saved as a reference only.
inline constexpr size_t maxEmbeddedBytes = (size_t) ModelStore::maxFileBytes;

// A session at the current schema, ready to apply.
struct Session
{
    int loadedSchemaVersion = 0; // as found in the blob, before migration
    ParamValues params = defaultParamValues();
    std::array<ModelReference, numSlots> slots;
    bool embedModels = false;
    // Embedded bytes that passed every check (user-local source, within the cap, hash matches the slot's sha256);
    // empty otherwise.
    std::array<juce::MemoryBlock, numSlots> embedded;
    std::array<juce::String, numSlots> embeddedExtension;
    // N13: the fitted phase correction in use when it was saved, with the capture (and cab) hashes and settings it was
    // fitted for (engine::autoalign::StoredFit), empty if none. A restore plays it verbatim when they still match, else
    // measures again.
    juce::String alignment;
};

// What writeSession() may embed.
struct EmbeddedModels
{
    bool enabled = false; // the session's flag; saved either way
    std::array<juce::MemoryBlock, numSlots> bytes; // candidate bytes for each slot (empty: none)
    size_t capBytes = maxEmbeddedBytes;
};

// The slots writeSession() embeds: embedding on, slot loaded or changed, source "local", bytes that hash to the
// reference's sha256, and a running total (amp first) within the cap. Never a TONE3000 model.
std::array<bool, numSlots> slotsToEmbed(const std::array<SlotReference, numSlots>& slots, const EmbeddedModels& embedding);

// ---- Migrations ----------------------------------------------------------------------------------
int schemaVersionOf(const juce::ValueTree& tree);
juce::ValueTree migrate_v0_to_v1(juce::ValueTree tree);
// Runs every migration from the tree's version to the current one. Newer trees pass through unchanged; reading
// them picks out what this build knows.
juce::ValueTree migrateToCurrent(juce::ValueTree tree);

// ---- Tree <-> Session ----------------------------------------------------------------------------
// Never fails: missing or malformed values take their defaults, out-of-range values are clamped. Embedded bytes
// are kept only within `embedCapBytes` (all slots together) and when they pass slotsToEmbed()'s checks.
Session readSession(const juce::ValueTree& currentSchemaTree, size_t embedCapBytes = maxEmbeddedBytes);
// Loaded (and changed) slots are also mirrored into modelPath/irPath, which is all older builds read.
juce::ValueTree writeSession(const ParamValues& params, const std::array<SlotReference, numSlots>& slots,
                             const EmbeddedModels& embedding = {}, const juce::String& alignment = {});

// ---- Blob ----------------------------------------------------------------------------------------
// Returns an invalid tree for anything that isn't an Umbriel Bass state blob (corrupt, truncated, foreign).
juce::ValueTree parseBlob(const void* data, int sizeInBytes);
void writeBlob(const juce::ValueTree& tree, juce::MemoryBlock& destData);
// parseBlob + migrateToCurrent + readSession; false if the blob was rejected.
bool readBlob(const void* data, int sizeInBytes, Session& result);

// Remembers which reference each slot holds, so a missing model survives save/restore unchanged and a loaded file
// is hashed once rather than on every save. The processor identifies "what's in the slot" by the installed
// model's address. Thread-safe.
class SlotReferences
{
public:
    // After a load or restore: `installed` is what the slot holds now (nullptr unless it loaded) and
    // `installedFile` the file it was loaded from (the store copy when it came from the store), and
    // `installedSha256` the hash of the bytes loaded from it (for a "changed" slot, not the reference's hash).
    void remember(int slot, const SlotReference& reference, const void* installed,
                  const juce::File& installedFile = {}, const juce::String& installedSha256 = {});
    // The slot's reference given what it holds now. If the slot changed since the last call, a new reference is
    // derived from the installed model's file (hashing it), or an empty one when nothing is installed.
    SlotReference resolve(int slot, const void* installed, const juce::File& installedFile);
    // The slot's contents were replaced or cleared: drops what it referenced, so a missing reference from a
    // restore doesn't come back once the user has loaded or cleared the slot.
    void forget(int slot);
    // A fresh instance of the same file replaced `previous` (a Quality switch): the reference, status and origin
    // carry over to it only if the entry described `previous` and the file still hashes to `installedSha256`, the
    // hash remembered for it. Otherwise (the file was overwritten since) the entry is forgotten, so the reference is
    // derived again from what now plays, and false is returned.
    bool carryOver(int slot, const void* previous, const void* installed, const juce::File& installedFile,
                   const juce::String& installedSha256);
    // The remembered reference without deriving one (no hashing); for display.
    SlotReference peek(int slot);

private:
    struct Entry
    {
        SlotReference reference;
        const void* installed = nullptr;
        juce::String installedPath; // the installed model's file: the path, or the store copy it was loaded from
        juce::String installedSha256; // the hash of the bytes loaded from it (empty: unknown)
    };
    std::mutex mutex;
    std::array<Entry, numSlots> entries;
};
} // namespace umbriel::state
