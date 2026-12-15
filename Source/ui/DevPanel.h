// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The Dev panel: one plain control for every registry parameter, generated from the registry, so a parameter added
// by any node shows up here without UI work. Known IDs are grouped by prefix; anything else lands in "Other". Plus
// the slots, meters and tuner as text. Reachable from the header until the designed panel covers everything.

#include "BoundControl.h"
#include "Widgets.h"

namespace umbriel::ui
{
class DevPanel : public juce::Component
{
public:
    explicit DevPanel(UiModel& model);
    ~DevPanel() override;

    void refresh(bool slow);
    void resized() override;
    void paint(juce::Graphics&) override;

    std::vector<BoundControl*> getControls() const;
    // The Dev panel group a parameter ID belongs to ("Other" for anything not grouped).
    static juce::String groupOf(const juce::String& id);
    static juce::StringArray groupOrder();

    // "Back to the editor": the panel is opened from the Settings menu, so it has its own way out.
    std::function<void()> onBack;
    juce::TextButton& getBackKey() noexcept { return backKey; }

private:
    struct Group
    {
        std::unique_ptr<ModulePanel> panel;
        std::vector<std::unique_ptr<BoundControl>> controls;
    };

    class Content : public juce::Component
    {
    public:
        explicit Content(DevPanel& owner) : owner(owner) {}
        void resized() override { owner.layOutContent(); }

    private:
        DevPanel& owner;
    };

    void layOutContent();
    int contentHeightFor(int width) const;

    UiModel& model;
    SlotLoader loader;
    juce::Viewport viewport;
    Content content { *this };
    std::vector<std::unique_ptr<Group>> groups;

    struct FileRow
    {
        juce::TextButton load, clear { "Clear" };
        juce::Label info;
    };
    FileRow modelRow, irRow;
    juce::TextButton styleDefaults { "Comp style defaults" }, backKey { "Back to the editor" };
    juce::Label meterReadout, tunerReadout;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DevPanel)
};
} // namespace umbriel::ui
