// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "UiSettings.h"

namespace umbriel::ui
{
namespace
{
juce::File& directoryOverride()
{
    static juce::File directory;
    return directory;
}

constexpr int maxSaneWidth = 10000, minSaneBaseWidth = 100;
constexpr int maxSaneSetupVersion = 1000;
} // namespace

UiSettings::UiSettings(juce::File dir) : directory(std::move(dir)) {}

juce::File UiSettings::defaultDirectory()
{
    if (directoryOverride() != juce::File())
        return directoryOverride();
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel Bass");
}

void UiSettings::setDefaultDirectoryForTesting(const juce::File& dir)
{
    directoryOverride() = dir;
}

std::unique_ptr<juce::XmlElement> UiSettings::toXml(const UiSettingsData& data)
{
    auto xml = std::make_unique<juce::XmlElement>("UMBRIEL_UI_SETTINGS");
    xml->setAttribute("version", 1);
    xml->setAttribute("theme", data.theme == ThemeVariant::dark ? "dark" : "light");
    if (data.editorWidth > 0)
    {
        xml->setAttribute("editorWidth", data.editorWidth);
        xml->setAttribute("editorBase", data.editorBaseWidth);
    }
    if (data.setupVersion > 0)
        xml->setAttribute("setupVersion", data.setupVersion);
    return xml;
}

UiSettingsData UiSettings::fromXml(const juce::XmlElement* xml)
{
    UiSettingsData data;
    if (xml == nullptr || !xml->hasTagName("UMBRIEL_UI_SETTINGS"))
        return data;
    data.theme = xml->getStringAttribute("theme") == "light" ? ThemeVariant::light : ThemeVariant::dark;
    const int width = xml->getIntAttribute("editorWidth", 0);
    // No base attribute: saved before N3, under the old base layout.
    const int base = xml->getIntAttribute("editorBase", UiSettingsData::legacyEditorBaseWidth);
    const bool sane = width > 0 && width <= maxSaneWidth && base >= minSaneBaseWidth && base <= maxSaneWidth;
    data.editorWidth = sane ? width : 0;
    data.editorBaseWidth = sane ? base : UiSettingsData::currentEditorBaseWidth;
    const int setup = xml->getIntAttribute("setupVersion", 0);
    data.setupVersion = setup > 0 && setup <= maxSaneSetupVersion ? setup : 0;
    return data;
}

UiSettingsData UiSettings::load() const
{
    const auto file = getFile();
    if (!file.existsAsFile() || file.getSize() > 64 * 1024)
        return {};
    const auto text = file.loadFileAsString().trim();
    if (!text.endsWithChar('>'))
        return {}; // truncated
    juce::XmlDocument document(text);
    const auto xml = document.getDocumentElement();
    if (!document.getLastParseError().isEmpty())
        return {}; // damaged: every value falls back, rather than whatever parsed before the damage
    return fromXml(xml.get());
}

bool UiSettings::save(const UiSettingsData& data) const
{
    if (!directory.createDirectory())
        return false;
    const auto file = getFile();
    juce::TemporaryFile temp(file, juce::TemporaryFile::useHiddenFile);
    if (!toXml(data)->writeTo(temp.getFile()))
        return false;
    if (failReplace)
        return false; // the TemporaryFile deletes itself; the real file was never touched
    return temp.overwriteTargetFileWithTemporary();
}

bool UiSettings::saveChanges(const UiSettingsData& baseline, const UiSettingsData& changed) const
{
    if (changed == baseline)
        return true;
    auto merged = load();
    if (changed.theme != baseline.theme)
        merged.theme = changed.theme;
    if (changed.editorWidth != baseline.editorWidth || changed.editorBaseWidth != baseline.editorBaseWidth)
    {
        merged.editorWidth = changed.editorWidth; // a width only means something with the base it was saved under
        merged.editorBaseWidth = changed.editorBaseWidth;
    }
    // Setup only ever moves forward: an editor that finished it never undoes another's.
    if (changed.setupVersion != baseline.setupVersion)
        merged.setupVersion = juce::jmax(merged.setupVersion, changed.setupVersion);
    return save(merged);
}
} // namespace umbriel::ui
