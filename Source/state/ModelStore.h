// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <functional>
#include <mutex>

#include <juce_core/juce_core.h>

// The local model store: a content-addressed copy of every capture (.nam) and IR (.wav) the player has loaded, so a
// session or rig still finds its model after the original file is moved, renamed or deleted.
//
//   <root>/<sha256>.nam | <sha256>.wav   the file's bytes, named by their SHA-256 (lowercase hex)
//   <root>/<sha256>.source               only for a source other than "local" (e.g. "tone3000"): the source name.
//                                        Never removed, so "never embed this file" can't be lost
//   <root>/index.json                    informational: original file name, source, import time per hash
//
// The files are the truth: find() re-hashes an entry every time before returning it,
// so a tampered or half-written entry is never used. The index only adds display information; a corrupt or missing
// index is treated as empty and rewritten on the next import. Writes go to a temporary file in the same folder and
// are renamed into place, so a crash or full disk never leaves a partial entry under a valid name.
//
// Several plugin instances (and processes) may share one store: entries are immutable and named by content, so
// concurrent imports of the same file write identical bytes. Concurrent index updates are last-writer-wins, which
// is why the index carries nothing that matters: a non-local source lives in its own marker file, written once,
// atomically, and never rewritten as "local".
//
// Off the audio thread only: everything here reads, hashes or writes files. Thread-safe.
namespace umbriel::state
{
namespace sources
{
inline constexpr const char* local = "local";       // a file the player loaded from disk
inline constexpr const char* tone3000 = "tone3000"; // downloaded from TONE3000: never embedded in sessions
} // namespace sources

class ModelStore
{
public:
    // The same cap as the model loader (NamModel::Limits::maxFileBytes, checked by a static_assert in the
    // processor): the store never holds a file the loader would refuse.
    static constexpr juce::int64 maxFileBytes = 16 * 1024 * 1024;

    // <user app data>/Umbriel Audio/Umbriel Bass/models. The environment variable UMBRIEL_BASS_MODEL_STORE, when
    // set to an absolute path, replaces it (portable installs; the test suite points every processor it creates,
    // including the shipped binaries it hosts, at a per-run temporary folder this way).
    static juce::File defaultRoot();
    // The platform location without the environment override. Computes a path only; nothing is created.
    static juce::File platformRoot();

    explicit ModelStore(const juce::File& root = defaultRoot());

    // Tests inject a root; the folder is created on the first import, not here.
    void setRoot(const juce::File& newRoot);
    juce::File getRoot() const;

    struct ImportResult
    {
        juce::String error; // empty on success
        juce::String sha256;
        juce::File file; // the store entry
        juce::String source; // as recorded in the store (a non-local source is sticky)
        bool wasAlreadyStored = false;

        bool ok() const { return error.isEmpty(); }
    };

    // Copies a .nam or .wav into the store (idempotent: an intact entry is left alone). A source other than "local"
    // (TONE3000, or one a newer build wrote) is recorded as is and stays recorded: a TONE3000 file loaded again from
    // disk is still never embedded. An empty source means "local".
    ImportResult importFile(const juce::File& file, const juce::String& source = sources::local);
    // The same for bytes from a saved session. `extension` is ".nam" or ".wav"; `expectedSha256`, when given, must
    // match the bytes or nothing is written.
    ImportResult importBytes(const juce::MemoryBlock& bytes, const juce::String& extension,
                             const juce::String& originalName, const juce::String& source,
                             const juce::String& expectedSha256 = {});

    // The intact entry for a hash, or File() if there is none (absent, tampered, truncated, malformed hash).
    juce::File find(const juce::String& sha256);

    struct Info
    {
        juce::String originalName, source, extension;
        juce::Time imported;
    };
    // From the index; empty fields when the hash isn't indexed. `source` is the recorded non-local source (marker
    // file) whatever the index says, else the index's, as written.
    Info info(const juce::String& sha256);

    // A lowercase 64-digit hex string: the only names find() and import accept (no path tricks via a session).
    static bool isValidSha256(const juce::String& text);
    // ".nam" or ".wav" for those extensions (any case), otherwise empty.
    static juce::String normalisedExtension(const juce::String& extensionOrFileName);
    // SHA-256 of a file's bytes (lowercase hex); empty if it can't be read or exceeds maxFileBytes.
    static juce::String hashFile(const juce::File& file);
    static juce::String hashBytes(const juce::MemoryBlock& bytes);

    // Test seam: the next import stops after writing its temporary file and before the rename, as a crash would,
    // leaving the temporary file behind (a later import removes leftovers older than an hour). No entry appears.
    void failNextImportBeforeRenameForTesting() { failBeforeRename = true; }
    // Test seam: called at the start of every import, outside the store's lock (so it may call into the store or
    // the processor), to reproduce a host saving the session while an import is in progress.
    void setImportHookForTesting(std::function<void()> hook) { importHook = std::move(hook); }

private:
    ImportResult store(const juce::MemoryBlock& bytes, const juce::String& sha256, const juce::String& extension,
                       const juce::String& originalName, const juce::String& source);
    juce::File findLocked(const juce::String& sha256);
    bool writeAtomically(const juce::File& target, const void* data, size_t size);
    juce::var readIndexLocked() const;
    void writeIndexLocked(const juce::var& index);
    juce::String markedSourceLocked(const juce::String& sha256) const;
    void markSourceLocked(const juce::String& sha256, const juce::String& source);

    mutable std::mutex mutex;
    juce::File root;
    bool failBeforeRename = false;
    std::function<void()> importHook;
};
} // namespace umbriel::state
