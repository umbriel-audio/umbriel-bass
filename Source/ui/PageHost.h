// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The N3 page area: every station's page is created once (createStationPage, Contracts.h) and kept, hidden, so its
// bound controls always exist; one shows at a time. The selected station is an editor-only state: Input by default,
// or the page this processor's editor showed last (never in the session, so it can't change the sound or a render).
// The < > keys walk the chain.

#include <array>
#include <functional>

#include "Contracts.h"
#include "UiModel.h"

namespace umbriel::ui
{
// Optional for a page: the editor's UI tick reaches the shown page through this (after UiModel::poll()), so a page
// needs no timer of its own and stops refreshing whenever the editor is hidden or closed.
class RefreshablePage
{
public:
    virtual ~RefreshablePage() = default;
    virtual void refreshPage(bool slow) = 0;
};

class PageHost : public juce::Component
{
public:
    using Factory = std::function<std::unique_ptr<juce::Component>(Station, UiModel&)>;
    explicit PageHost(UiModel& model, Factory factory = {}); // empty: createStationPage
    ~PageHost() override;

    void select(Station station);
    Station getSelected() const noexcept { return selected; }
    // Walks the chain: -1 the previous station, +1 the next (no wrap: Input has no previous, Output no next).
    void step(int delta);
    juce::Component& getPage(Station station) noexcept { return *pages[(size_t) station]; }
    juce::Component& getVisiblePage() noexcept { return getPage(selected); }
    juce::TextButton& getPreviousKey() noexcept { return previousKey; }
    juce::TextButton& getNextKey() noexcept { return nextKey; }
    std::function<void(Station)> onSelected; // after the shown page changed (the chain row follows)

    // No paint: the panel draws the page well, with the selected station's tab, as one shape under this component.
    void resized() override;

private:
    void updateKeys();
    void layoutKeys();

    UiModel& model;
    std::array<std::unique_ptr<juce::Component>, std::size(allStations)> pages;
    Station selected = Station::input;
    juce::TextButton previousKey, nextKey;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PageHost)
};
} // namespace umbriel::ui
