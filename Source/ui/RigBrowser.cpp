// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "RigBrowser.h"

#include <algorithm>

#include "ThemeLookAndFeel.h"

namespace umbriel::ui
{
RigBrowser::RigBrowser(UiModel& m) : model(m)
{
    setTitle("Rig browser");
    factoryHeading.setText("Factory rigs", juce::dontSendNotification);
    userHeading.setText("Your rigs", juce::dontSendNotification);
    emptyUserHint.setText("None yet: Save in the header keeps what plays as a rig.", juce::dontSendNotification);
    for (auto* label : { &factoryHeading, &userHeading, &emptyUserHint })
    {
        label->setFont(juce::FontOptions(label == &emptyUserHint ? 12.0f : 13.0f)
                           .withStyle(label == &emptyUserHint ? "Regular" : "Bold"));
        content.addAndMakeVisible(*label);
    }
    viewport.setViewedComponent(&content, false);
    viewport.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport);
    refreshList();
}

RigBrowser::~RigBrowser()
{
    viewport.setViewedComponent(nullptr, false);
}

void RigBrowser::refreshList()
{
    for (auto& row : rows)
    {
        content.removeChildComponent(row.load.get());
        content.removeChildComponent(row.remove.get());
    }
    rows.clear();

    const auto current = model.getCurrentRigId();
    for (const auto& entry : model.listRigs())
    {
        Row row;
        row.entry = entry;
        const auto label = entry.name + (entry.category.isNotEmpty() ? "  -  " + entry.category : juce::String());
        const auto tick = juce::String::charToString((juce::juce_wchar) 0x2713) + " "; // check mark: the current rig
        row.load = std::make_unique<juce::TextButton>((entry.id == current ? tick : juce::String()) + label);
        // A screen reader reads the title, not the button text, so it carries the check mark's meaning too.
        row.load->setTitle("Load rig " + entry.name + (entry.id == current ? ", the current rig" : juce::String()));
        row.load->setTooltip(entry.description);
        // Deferred: loading rebuilds the rows (deleting this button) and may close the browser.
        row.load->onClick = [safe = juce::Component::SafePointer<RigBrowser>(this), id = entry.id]
        {
            juce::MessageManager::callAsync([safe, id]
                                            {
                                                if (safe != nullptr)
                                                    safe->loadRig(id);
                                            });
        };
        content.addAndMakeVisible(*row.load);
        if (!entry.factory)
        {
            row.remove = std::make_unique<juce::TextButton>("Delete");
            row.remove->setTitle("Delete rig " + entry.name);
            row.remove->onClick = [this, id = entry.id, name = entry.name] { confirmDelete(id, name); };
            content.addAndMakeVisible(*row.remove);
        }
        rows.push_back(std::move(row));
    }
    const int count = (int) rows.size();
    const int headings = 2 + (std::none_of(rows.begin(), rows.end(), [](const Row& r) { return !r.entry.factory; }) ? 1 : 0);
    setSize(preferredWidth, juce::jmin(maxHeight, (count + headings) * rowHeight + 16));
    resized();
}

juce::String RigBrowser::loadRig(const juce::String& id)
{
    const auto message = model.loadRig(id);
    refreshList();
    if (onRigLoaded)
        onRigLoaded(message);
    return message;
}

juce::String RigBrowser::deleteRig(const juce::String& id)
{
    const auto error = model.deleteRig(id);
    refreshList();
    return error;
}

void RigBrowser::confirmDelete(const juce::String& id, const juce::String& name)
{
    const auto options = juce::MessageBoxOptions::makeOptionsOkCancel(
        juce::MessageBoxIconType::QuestionIcon, "Delete rig", "Delete your rig \"" + name + "\"? This can't be undone.",
        "Delete", "Cancel", this);
    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<RigBrowser>(this), id](int button)
                                 {
                                     if (safe == nullptr || button != 1)
                                         return;
                                     if (const auto error = safe->deleteRig(id); error.isNotEmpty())
                                         juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                                "Delete rig", error);
                                 });
}

juce::TextButton* RigBrowser::findLoadButton(const juce::String& id)
{
    for (auto& row : rows)
        if (row.entry.id == id)
            return row.load.get();
    return nullptr;
}

juce::TextButton* RigBrowser::findDeleteButton(const juce::String& id)
{
    for (auto& row : rows)
        if (row.entry.id == id)
            return row.remove.get();
    return nullptr;
}

void RigBrowser::paint(juce::Graphics& g)
{
    g.fillAll(tokenColour(*this, Token::surfaceRaised));
}

void RigBrowser::resized()
{
    viewport.setBounds(getLocalBounds().reduced(4));
    const int width = juce::jmax(100, viewport.getWidth() - viewport.getScrollBarThickness());
    int y = 4;
    const auto place = [&](juce::Component& c, int x, int w)
    {
        c.setBounds(x, y, w, rowHeight - 4);
    };
    place(factoryHeading, 4, width - 8);
    y += rowHeight;
    bool userStarted = false;
    for (auto& row : rows)
    {
        if (!row.entry.factory && !userStarted)
        {
            userStarted = true;
            place(userHeading, 4, width - 8);
            y += rowHeight;
        }
        place(*row.load, 4, width - (row.remove != nullptr ? 80 : 8));
        if (row.remove != nullptr)
            place(*row.remove, width - 72, 68);
        y += rowHeight;
    }
    emptyUserHint.setVisible(!userStarted);
    if (!userStarted)
    {
        place(userHeading, 4, width - 8);
        y += rowHeight;
        place(emptyUserHint, 4, width - 8);
        y += rowHeight;
    }
    content.setSize(width, y + 4);
}
} // namespace umbriel::ui
