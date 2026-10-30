// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/Tone3000Types.h"

#include <cmath>

namespace umbriel::net
{
namespace
{
// Ids arrive as numbers; accept digit strings too. 0 = absent or not an id.
juce::int64 idOf(const juce::var& v)
{
    if (v.isInt() || v.isInt64())
        return (juce::int64) v;
    if (v.isDouble())
    {
        const auto d = (double) v;
        return d >= 1.0 && d < 9.0e15 && d == std::floor(d) ? (juce::int64) d : 0;
    }
    if (v.isString() && v.toString().isNotEmpty() && v.toString().containsOnly("0123456789")
        && v.toString().length() < 16)
        return v.toString().getLargeIntValue();
    return 0;
}

juce::String text(const juce::var& object, const char* key)
{
    const auto v = object.getProperty(key, {});
    return v.isVoid() || v.isUndefined() || v.isObject() || v.isArray() ? juce::String() : v.toString();
}

// Strings, or objects with a `name` (tags, makes) or `url` (images), into a StringArray.
juce::StringArray strings(const juce::var& array)
{
    juce::StringArray out;
    if (auto* items = array.getArray())
        for (const auto& item : *items)
        {
            if (item.isString())
                out.add(item.toString());
            else if (item.isObject())
            {
                const auto name = text(item, "name");
                out.add(name.isNotEmpty() ? name : text(item, "url"));
            }
        }
    out.removeEmptyStrings();
    return out;
}
} // namespace

juce::String TokenSet::toJson() const
{
    auto* object = new juce::DynamicObject();
    object->setProperty("access_token", accessToken);
    object->setProperty("refresh_token", refreshToken);
    object->setProperty("expires_at_ms", expiresAtMs);
    return juce::JSON::toString(juce::var(object), true);
}

TokenSet TokenSet::fromJson(const juce::String& json)
{
    TokenSet tokens;
    const auto parsed = juce::JSON::parse(json);
    if (!parsed.isObject())
        return tokens;
    tokens.accessToken = text(parsed, "access_token");
    tokens.refreshToken = text(parsed, "refresh_token");
    tokens.expiresAtMs = (juce::int64) parsed.getProperty("expires_at_ms", 0);
    return tokens;
}

std::optional<Tone> parseTone(const juce::var& json, juce::String& error)
{
    if (!json.isObject())
    {
        error = "TONE3000 sent an unreadable tone (not a JSON object).";
        return std::nullopt;
    }
    Tone tone;
    tone.id = idOf(json.getProperty("id", {}));
    tone.title = text(json, "title");
    if (tone.id == 0 || tone.title.isEmpty())
    {
        error = "TONE3000 sent a tone without an id or title.";
        return std::nullopt;
    }
    tone.description = text(json, "description");
    tone.gear = text(json, "gear");
    tone.format = text(json, "format");
    tone.license = text(json, "license");
    tone.url = text(json, "url");
    tone.images = strings(json.getProperty("images", {}));
    tone.sizes = strings(json.getProperty("sizes", {}));
    tone.tags = strings(json.getProperty("tags", {}));
    tone.makes = strings(json.getProperty("makes", {}));
    tone.modelsCount = (int) json.getProperty("models_count", 0);
    tone.isPublic = (bool) json.getProperty("is_public", true);

    const auto user = json.getProperty("user", {});
    if (user.isObject())
    {
        tone.creator.id = idOf(user.getProperty("id", {}));
        tone.creator.username = text(user, "username");
        tone.creator.displayName = text(user, "display_name");
        tone.creator.url = text(user, "url");
        tone.creator.avatarUrl = text(user, "avatar_url");
        tone.creator.verified = (bool) user.getProperty("is_verified", false);
    }
    if (tone.creator.id == 0)
        tone.creator.id = idOf(json.getProperty("user_id", {}));
    return tone;
}

std::optional<std::vector<Model>> parseModels(const juce::var& json, juce::String& error)
{
    const auto list = json.isArray() ? json : json.getProperty("data", {});
    auto* items = list.getArray();
    if (items == nullptr)
    {
        error = "TONE3000 sent an unreadable model list.";
        return std::nullopt;
    }
    std::vector<Model> models;
    for (const auto& item : *items)
    {
        Model model;
        model.id = idOf(item.getProperty("id", {}));
        model.toneId = idOf(item.getProperty("tone_id", {}));
        model.name = text(item, "name");
        model.size = text(item, "size");
        model.architectureVersion = text(item, "architecture_version");
        model.modelUrl = text(item, "model_url");
        if (model.id == 0 || model.modelUrl.isEmpty())
            continue; // a model we can't download is not offered
        models.push_back(model);
    }
    return models;
}

std::optional<TokenSet> parseTokenResponse(const juce::var& json, juce::int64 nowMs, const juce::String& previousRefreshToken,
                                           juce::String& error)
{
    TokenSet tokens;
    tokens.accessToken = text(json, "access_token");
    if (!json.isObject() || tokens.accessToken.isEmpty())
    {
        error = "TONE3000 sent no access token.";
        return std::nullopt;
    }
    tokens.refreshToken = text(json, "refresh_token");
    if (tokens.refreshToken.isEmpty())
        tokens.refreshToken = previousRefreshToken;
    const auto expiresIn = (juce::int64) json.getProperty("expires_in", 3600);
    tokens.expiresAtMs = nowMs + juce::jlimit((juce::int64) 0, (juce::int64) 365 * 24 * 3600, expiresIn) * 1000;
    return tokens;
}
} // namespace umbriel::net
