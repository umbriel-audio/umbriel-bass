// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Rig.h"

namespace umbriel::state
{
namespace
{
const juce::Identifier formatId { "format" };
const juce::Identifier versionId { "version" };
const juce::Identifier paramsId { "params" };
const juce::Identifier slotsId { "slots" };
const juce::Identifier creditsId { "credits" };
const juce::Identifier sourceId { "source" };
const juce::Identifier sha256Id { "sha256" };
const juce::Identifier fileHintId { "fileHint" };
const juce::Identifier titleId { "title" };
const juce::Identifier nameId { "name" };
const juce::Identifier categoryId { "category" };
const juce::Identifier descriptionId { "description" };
const juce::Identifier toneIdId { "toneId" };
const juce::Identifier modelIdId { "modelId" };
const juce::Identifier creatorId { "creator" };

bool isNumber(const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

bool hasLongString(const juce::var& v, int limit)
{
    if (v.isString())
        return v.toString().length() > limit;
    if (auto* array = v.getArray())
        return std::any_of(array->begin(), array->end(), [limit](const juce::var& e) { return hasLongString(e, limit); });
    if (auto* object = v.getDynamicObject())
        for (const auto& property : object->getProperties())
            if (property.name.toString().length() > limit || hasLongString(property.value, limit))
                return true;
    return false;
}

float readParam(const params::Spec& spec, const juce::var& v)
{
    using params::Kind;
    if (spec.kind == Kind::choice && v.isString())
    {
        const int index = params::choiceNames(spec).indexOf(v.toString(), true);
        return index >= 0 ? (float) index : spec.defaultValue;
    }
    if (spec.kind == Kind::boolean && v.isBool())
        return (bool) v ? 1.0f : 0.0f;
    if (isNumber(v))
        return params::sanitise(spec, (double) v);
    return spec.defaultValue;
}

juce::var writeParam(const params::Spec& spec, float value)
{
    using params::Kind;
    switch (spec.kind)
    {
        case Kind::boolean:
            return value > 0.5f;
        case Kind::choice:
        {
            const auto names = params::choiceNames(spec);
            const int index = juce::roundToInt(value);
            return juce::isPositiveAndBelow(index, names.size()) ? juce::var(names[index]) : juce::var(index);
        }
        case Kind::floating:
        default:
            return std::round((double) value * 1000.0) / 1000.0; // no float noise like 1.2999999523
    }
}

// The object stored under `key`, created (or replacing a non-object) if needed.
juce::DynamicObject& childObject(juce::DynamicObject& parent, const juce::Identifier& key)
{
    if (auto* existing = parent.getProperty(key).getDynamicObject())
        return *existing;
    auto* created = new juce::DynamicObject();
    parent.setProperty(key, juce::var(created));
    return *created;
}

// A whole, non-negative id (JSON numbers arrive as int, int64 or double); 0 otherwise.
juce::int64 readId(const juce::var& v)
{
    if (v.isInt() || v.isInt64())
        return juce::jmax((juce::int64) 0, (juce::int64) v);
    if (!v.isDouble())
        return 0;
    const double d = (double) v;
    if (!std::isfinite(d) || d < 0.0 || d != std::floor(d) || d > 9.0e15)
        return 0;
    return (juce::int64) d;
}

void setOrRemove(juce::DynamicObject& object, const juce::Identifier& key, const juce::String& text)
{
    if (text.isNotEmpty())
        object.setProperty(key, text);
    else
        object.removeProperty(key);
}

void setOrRemove(juce::DynamicObject& object, const juce::Identifier& key, juce::int64 id)
{
    if (id != 0)
        object.setProperty(key, id);
    else
        object.removeProperty(key);
}
} // namespace

bool isRigParameter(size_t registryIndex)
{
    if (registryIndex >= params::registry.size())
        return false;
    const std::string_view id { params::registry[registryIndex].id };
    return std::none_of(perPlayerParameters.begin(), perPlayerParameters.end(),
                        [id](const char* p) { return id == std::string_view(p); });
}

juce::Result Rig::parse(const juce::String& json)
{
    juce::var root;
    const auto parsed = juce::JSON::parse(json, root);
    if (parsed.failed())
        return parsed;
    auto* object = root.getDynamicObject();
    if (object == nullptr)
        return juce::Result::fail("A rig must be a JSON object");
    if (object->getProperty(formatId).toString() != formatName)
        return juce::Result::fail("Not an Umbriel Bass rig (format must be \"" + juce::String(formatName) + "\")");

    const auto version = object->getProperty(versionId);
    if (!isNumber(version) || (double) version != std::floor((double) version) || (int) version < 1)
        return juce::Result::fail("Invalid rig version");
    if ((int) version > formatVersion)
        return juce::Result::fail("This rig needs a newer Umbriel Bass (rig version " + version.toString() + ")");
    if (hasLongString(root, maxStringLength))
        return juce::Result::fail("Rigs reference models by hash and can't embed data");

    Rig result;
    const auto topText = [object](const juce::Identifier& key)
    { return object->getProperty(key).isString() ? object->getProperty(key).toString() : juce::String(); };
    result.name = topText(nameId);
    result.category = topText(categoryId);
    result.description = topText(descriptionId);

    const auto paramsVar = object->getProperty(paramsId);
    for (size_t i = 0; i < params::registry.size(); ++i)
    {
        const auto& spec = params::registry[i];
        if (paramsVar.hasProperty(spec.id))
            result.params[i] = readParam(spec, paramsVar[spec.id]);
    }

    const auto slotsVar = object->getProperty(slotsId);
    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto slotVar = slotsVar[slotName(slot)];
        auto& target = result.slots[(size_t) slot];
        const auto text = [&slotVar](const juce::Identifier& key, const juce::String& fallback)
        { return slotVar.hasProperty(key) && slotVar[key].isString() ? slotVar[key].toString() : fallback; };
        target.source = text(sourceId, target.source);
        target.sha256 = text(sha256Id, {});
        target.fileHint = text(fileHintId, {});
        target.title = text(titleId, {});
        target.creator = text(creatorId, {});
        target.toneId = readId(slotVar[toneIdId]);
        target.modelId = readId(slotVar[modelIdId]);
    }

    if (auto* credits = object->getProperty(creditsId).getArray())
        result.credits = *credits;

    result.document = root;
    *this = std::move(result);
    return juce::Result::ok();
}

juce::String Rig::toJson() const
{
    // Start from the parsed document so unknown keys at every level survive.
    juce::var root = document.getDynamicObject() != nullptr ? document.clone() : juce::var(new juce::DynamicObject());
    auto& object = *root.getDynamicObject();

    object.setProperty(formatId, formatName);
    object.setProperty(versionId, formatVersion);
    setOrRemove(object, nameId, name);
    setOrRemove(object, categoryId, category);
    setOrRemove(object, descriptionId, description);

    auto& paramsObject = childObject(object, paramsId);
    for (size_t i = 0; i < params::registry.size(); ++i)
        paramsObject.setProperty(params::registry[i].id, writeParam(params::registry[i], params[i]));

    auto& slotsObject = childObject(object, slotsId);
    for (int slot = 0; slot < numSlots; ++slot)
    {
        const auto& source = slots[(size_t) slot];
        auto& slotObject = childObject(slotsObject, slotName(slot));
        slotObject.setProperty(sourceId, source.source);
        slotObject.setProperty(sha256Id, source.sha256);
        slotObject.setProperty(fileHintId, source.fileHint);
        slotObject.setProperty(titleId, source.title);
        setOrRemove(slotObject, toneIdId, source.toneId);
        setOrRemove(slotObject, modelIdId, source.modelId);
        setOrRemove(slotObject, creatorId, source.creator);
    }

    object.setProperty(creditsId, juce::var(credits));
    return juce::JSON::toString(root, juce::JSON::FormatOptions().withSpacing(juce::JSON::Spacing::multiLine));
}
} // namespace umbriel::state
