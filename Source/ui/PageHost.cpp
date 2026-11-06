// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PageHost.h"

#include "ThemeLookAndFeel.h"

namespace umbriel::ui
{
namespace
{
constexpr int keyWidth = 110, keyHeight = 26, keyMargin = 14;
} // namespace

PageHost::PageHost(UiModel& m, Factory factory) : model(m)
{
    setTitle("Page");
    int order = 0;
    for (auto s : allStations)
    {
        auto page = factory ? factory(s, model) : createStationPage(s, model);
        if (page == nullptr)
            page = std::make_unique<juce::Component>();
        if (page->getTitle().isEmpty())
            page->setTitle(stationName(s) + " page");
        page->setExplicitFocusOrder(++order);
        addChildComponent(*page);
        pages[(size_t) s] = std::move(page);
    }
    for (auto* key : { &previousKey, &nextKey })
    {
        style::setKeyKind(*key, style::KeyKind::key);
        key->setExplicitFocusOrder(++order);
        addAndMakeVisible(*key);
    }
    previousKey.onClick = [this] { step(-1); };
    nextKey.onClick = [this] { step(1); };
    // The memory lives on the processor instance, so a new instance (even at a freed one's address) opens on Input.
    const int last = model.getEditorStation();
    select(juce::isPositiveAndBelow(last, (int) std::size(allStations)) ? allStations[(size_t) last] : Station::input);
}

PageHost::~PageHost() = default;

void PageHost::select(Station station)
{
    selected = station;
    for (auto s : allStations)
        pages[(size_t) s]->setVisible(s == station);
    model.setEditorStation((int) station);
    updateKeys();
    if (onSelected)
        onSelected(station);
}

void PageHost::step(int delta)
{
    const int next = (int) selected + delta;
    if (juce::isPositiveAndBelow(next, (int) std::size(allStations)))
        select(allStations[(size_t) next]);
}

void PageHost::updateKeys()
{
    const int index = (int) selected;
    const auto arrow = [](const char* utf8) { return juce::String::fromUTF8(utf8); };
    const bool hasPrevious = index > 0, hasNext = index + 1 < (int) std::size(allStations);
    previousKey.setVisible(hasPrevious);
    nextKey.setVisible(hasNext);
    if (hasPrevious)
    {
        const auto name = stationName(allStations[(size_t) index - 1]);
        previousKey.setButtonText(arrow("\xe2\x80\xb9 ") + name.toUpperCase());
        previousKey.setTitle("Previous page: " + name);
    }
    if (hasNext)
    {
        const auto name = stationName(allStations[(size_t) index + 1]);
        nextKey.setButtonText(name.toUpperCase() + arrow(" \xe2\x80\xba"));
        nextKey.setTitle("Next page: " + name);
    }
}

void PageHost::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillRoundedRectangle(area, 4.0f);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(area, 4.0f, 1.0f);
}

void PageHost::resized()
{
    for (auto& page : pages)
        page->setBounds(getLocalBounds()); // hidden pages too: their controls are laid out (and testable)
    auto keys = getLocalBounds().reduced(keyMargin).removeFromTop(keyHeight);
    nextKey.setBounds(keys.removeFromRight(keyWidth));
    keys.removeFromRight(8);
    previousKey.setBounds(keys.removeFromRight(keyWidth));
}
} // namespace umbriel::ui
