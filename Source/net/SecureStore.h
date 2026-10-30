// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <mutex>

#include <juce_core/juce_core.h>

// Where the TONE3000 tokens live between sessions. One secret (the token set, as JSON) per store.
//  - Windows: Credential Manager (a generic credential per target name; split across numbered parts if the secret is
//    bigger than one credential blob). Visible to the signed-in user only.
//  - Linux: no keyring dependency yet. Fallback: a file in the app-data folder created owner-only (0600, in a 0700
//    folder), written atomically, and refused on load if anyone else can read it or it isn't a regular file.
//  - macOS: not implemented yet (Keychain, later): isPersistent() is false and the service keeps tokens in memory
//    only, so the user signs in again each session.
// Secrets never go to logs: nothing in here logs at all.
namespace umbriel::net
{
class TokenStore
{
public:
    virtual ~TokenStore() = default;
    virtual bool save(const juce::String& secret) = 0;
    virtual juce::String load() = 0; // empty if nothing is stored
    virtual bool remove() = 0; // true when nothing is stored afterwards
    virtual bool isPersistent() const = 0;
};

class MemoryTokenStore : public TokenStore
{
public:
    bool save(const juce::String& secret) override
    {
        std::lock_guard lock(mutex);
        value = secret;
        return true;
    }
    juce::String load() override
    {
        std::lock_guard lock(mutex);
        return value;
    }
    bool remove() override
    {
        std::lock_guard lock(mutex);
        value.clear();
        return true;
    }
    bool isPersistent() const override { return false; }

private:
    std::mutex mutex;
    juce::String value;
};

class SecureStore : public TokenStore
{
public:
    static constexpr const char* defaultTarget = "Umbriel Bass/TONE3000";

    // `target` names the credential (Windows) or the file (Linux fallback, under `fallbackFolder`). Tests use their
    // own target and folder and remove them afterwards.
    explicit SecureStore(const juce::String& target = defaultTarget,
                         const juce::File& fallbackFolder = defaultFallbackFolder());

    static juce::File defaultFallbackFolder();
    static const char* backendName();

    bool save(const juce::String& secret) override;
    juce::String load() override;
    bool remove() override;
    bool isPersistent() const override;

    // Linux fallback: the file a secret goes to (for tests and docs); File() on other platforms.
    juce::File fallbackFile() const;

private:
    juce::String target;
    juce::File folder;
    std::mutex mutex;
};
} // namespace umbriel::net
