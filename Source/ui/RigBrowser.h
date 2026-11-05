// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The rig browser (N23): opened by clicking the rig name in the header. Two sections, the factory rigs (in library
// order) and the player's own rigs (by name); clicking a rig loads it, and a user rig has a Delete button (with a
// confirmation). The current rig is ticked. Message thread only.

#include <functional>
#include <memory>
#include <vector>

#include "UiModel.h"

namespace umbriel::ui
{
class RigBrowser : public juce::Component
{
public:
    explicit RigBrowser(UiModel& model);
    ~RigBrowser() override;

    // Rebuilds the rows from the library.
    void refreshList();
    // A row's click: loads the rig and calls onRigLoaded with the load's message (empty when everything loaded).
    juce::String loadRig(const juce::String& id);
    // Deletes a user rig without asking (the Delete button asks first) and rebuilds the rows.
    juce::String deleteRig(const juce::String& id);

    std::function<void(const juce::String& message)> onRigLoaded;

    juce::TextButton* findLoadButton(const juce::String& id);
    juce::TextButton* findDeleteButton(const juce::String& id);
    int getNumRigs() const noexcept { return (int) rows.size(); }

    static constexpr int preferredWidth = 360, rowHeight = 28, maxHeight = 440;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void confirmDelete(const juce::String& id, const juce::String& name);

    struct Row
    {
        UiModel::RigEntry entry;
        std::unique_ptr<juce::TextButton> load, remove;
    };
    UiModel& model;
    juce::Viewport viewport;
    juce::Component content;
    juce::Label factoryHeading, userHeading, emptyUserHint;
    std::vector<Row> rows;
};
} // namespace umbriel::ui
