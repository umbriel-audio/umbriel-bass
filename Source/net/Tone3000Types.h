// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

// Plain structs for what the TONE3000 API returns (field names from tone3000.com/api, read 2026-10-30), and lenient
// parsers: unknown fields are ignored, missing optional ones stay empty, and a missing required one is a readable
// error. The attribution fields (creator, licence, links) are kept verbatim: the API terms forbid altering them.
namespace umbriel::net
{
struct Creator
{
    juce::int64 id = 0;
    juce::String username, displayName, url, avatarUrl;
    bool verified = false;

    juce::String name() const { return displayName.isNotEmpty() ? displayName : username; }
};

struct Tone
{
    juce::int64 id = 0;
    juce::String title, description;
    juce::String gear; // amp, amp-cab, pedal, outboard, cab, ...
    juce::String format; // nam, ir, ...
    juce::String license; // shown with the tone; never altered
    juce::String url; // the tone's page on tone3000.com ("Open on TONE3000")
    Creator creator;
    juce::StringArray images, sizes, tags, makes;
    int modelsCount = 0;
    bool isPublic = true;
};

struct Model
{
    juce::int64 id = 0;
    juce::int64 toneId = 0;
    juce::String name;
    juce::String size; // standard, lite, feather, nano, custom
    juce::String architectureVersion; // "1", "2", "custom" or empty
    juce::String modelUrl; // fetched with the user's Bearer token, through the host allow-list
};

struct TokenSet
{
    juce::String accessToken, refreshToken;
    juce::int64 expiresAtMs = 0; // wall clock (juce::Time::currentTimeMillis)

    bool isValid() const { return accessToken.isNotEmpty(); }
    juce::String toJson() const;
    static TokenSet fromJson(const juce::String& json);
};

std::optional<Tone> parseTone(const juce::var& json, juce::String& error);
// Accepts the paginated envelope ({ data: [...] }) or a bare array.
std::optional<std::vector<Model>> parseModels(const juce::var& json, juce::String& error);
// A token endpoint response; `previousRefreshToken` is kept when a refresh response carries none.
std::optional<TokenSet> parseTokenResponse(const juce::var& json, juce::int64 nowMs, const juce::String& previousRefreshToken,
                                           juce::String& error);
} // namespace umbriel::net
