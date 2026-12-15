// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "DevPanel.h"

namespace umbriel::ui
{
namespace
{
constexpr int margin = 12, topHeight = 2 * 34 + 2 * 22 + 8, maxColumns = 8;

bool isOneOf(const juce::String& id, std::initializer_list<const char*> list)
{
    for (const auto* candidate : list)
        if (id == candidate)
            return true;
    return false;
}
} // namespace

juce::StringArray DevPanel::groupOrder()
{
    return { "Input", "Comp", "Split", "EQ", "Gate", "Output", "Tuner", "Other" };
}

juce::String DevPanel::groupOf(const juce::String& id)
{
    namespace pid = umbriel::params;
    if (isOneOf(id, { pid::input, pid::subHpf, pid::normalize, pid::quality, pid::irEnabled }))
        return "Input";
    if (id.startsWith("comp"))
        return "Comp";
    if (id.startsWith("split") || id.startsWith("fizz")
        || isOneOf(id, { ids::cleanLevel, ids::ampLevel, ids::lowGlue, ids::drive, ids::grunt, ids::attack,
                         ids::cabPlacement, ids::mode, ids::blend, ids::levelLock, ids::cleanLpf, ids::ampHpf }))
        return "Split";
    if (id.startsWith("eq"))
        return "EQ";
    if (id.startsWith("gate"))
        return "Gate";
    if (isOneOf(id, { pid::output, pid::outputMute, pid::limiterOn, pid::safeDi, ids::trueDi }))
        return "Output";
    if (id.startsWith("tuner"))
        return "Tuner";
    return "Other";
}

DevPanel::DevPanel(UiModel& m) : model(m), loader(m)
{
    // Generated: one control per registry parameter, in registry order within its group.
    const auto order = groupOrder();
    std::vector<std::unique_ptr<Group>> byName((size_t) order.size());
    for (const auto& spec : umbriel::params::registry)
    {
        const auto groupName = groupOf(spec.id);
        auto& group = byName[(size_t) order.indexOf(groupName)];
        if (group == nullptr)
        {
            group = std::make_unique<Group>();
            group->panel = std::make_unique<ModulePanel>(groupName);
        }
        auto label = juce::String(spec.name);
        if (label.startsWith(groupName + " "))
            label = label.substring(groupName.length() + 1);
        group->controls.push_back(std::make_unique<BoundControl>(model, spec.id, label));
        group->panel->addCell(*group->controls.back());
    }
    for (auto& group : byName)
        if (group != nullptr)
        {
            group->panel->setColumns(juce::jmin(maxColumns, (int) group->controls.size()));
            content.addAndMakeVisible(*group->panel);
            groups.push_back(std::move(group));
        }

    const auto setUpRow = [this](FileRow& row, UiModel::Slot slot, const juce::String& text)
    {
        row.load.setButtonText(text);
        row.load.onClick = [this, slot] { loader.choose(slot, [this] { refresh(true); }); };
        row.clear.onClick = [this, slot]
        {
            model.clear(slot);
            refresh(true);
        };
        row.info.setJustificationType(juce::Justification::centredLeft);
        row.info.setMinimumHorizontalScale(0.7f);
        content.addAndMakeVisible(row.load);
        content.addAndMakeVisible(row.clear);
        content.addAndMakeVisible(row.info);
    };
    setUpRow(modelRow, UiModel::Slot::model, "Load capture...");
    setUpRow(irRow, UiModel::Slot::ir, "Load IR...");

    styleDefaults.onClick = [this] { model.applyCompStyleDefaults(); };
    content.addAndMakeVisible(styleDefaults);
    // The way back: the panel is opened from a menu, so it carries its own exit.
    backKey.onClick = [this]
    {
        if (onBack)
            onBack();
    };
    content.addAndMakeVisible(backKey);
    for (auto* readout : { &meterReadout, &tunerReadout })
    {
        readout->setJustificationType(juce::Justification::centredLeft);
        readout->setFont(juce::FontOptions(14.0f));
        content.addAndMakeVisible(*readout);
    }

    viewport.setViewedComponent(&content, false);
    viewport.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport);
    refresh(true);
}

DevPanel::~DevPanel() = default;

std::vector<BoundControl*> DevPanel::getControls() const
{
    std::vector<BoundControl*> result;
    for (const auto& group : groups)
        for (const auto& control : group->controls)
            result.push_back(control.get());
    return result;
}

void DevPanel::refresh(bool slow)
{
    const auto& r = model.getReadings();
    juce::String text;
    text << "In " << UiModel::formatDb(r.inputDb) << " dBFS   Out " << UiModel::formatDb(r.outputDb)
         << " dBFS   Comp GR " << juce::String(std::abs(r.compGainReductionDb), 1) << " dB   Limiter "
         << juce::String(std::abs(r.limiterReductionDb), 1) << " dB   Gate " << (r.gateOpen ? "open" : "closed")
         << "   " << (r.nanFlag ? "NaN GUARD TRIPPED (capture reset)" : "NaN guard ok");
    meterReadout.setText(text, juce::dontSendNotification);
    meterReadout.setColour(juce::Label::textColourId, tokenColour(*this, r.nanFlag ? Token::warning : Token::ink));

    juce::String tuner = "Tuner: ";
    if (r.tuner.hasNote)
        tuner << r.tuner.noteName << r.tuner.octave << "  " << (r.tuner.cents >= 0.0 ? "+" : "")
              << juce::String(r.tuner.cents, 1) << " c  (" << juce::String(r.tuner.hz, 2) << " Hz)";
    else
        tuner << "--";
    tunerReadout.setText(tuner, juce::dontSendNotification);

    if (!slow)
        return;
    for (auto [row, slot] : { std::pair { &modelRow, UiModel::Slot::model }, std::pair { &irRow, UiModel::Slot::ir } })
    {
        const auto info = model.getSlotInfo(slot);
        row->info.setText(info.state == UiModel::SlotState::empty ? juce::String("Empty")
                                                                   : info.name + "  -  " + info.detail,
                          juce::dontSendNotification);
        row->load.setButtonText(info.state == UiModel::SlotState::missing
                                    ? juce::String("Locate...")
                                    : juce::String(slot == UiModel::Slot::model ? "Load capture..." : "Load IR..."));
    }
}

void DevPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokenColour(*this, Token::surface));
}

int DevPanel::contentHeightFor(int width) const
{
    int x = 0, y = topHeight, rowHeight = 0;
    for (const auto& group : groups)
    {
        const int w = group->panel->preferredWidth(), h = group->panel->preferredHeight();
        if (x > 0 && x + w > width)
        {
            x = 0;
            y += rowHeight + layout::gap;
            rowHeight = 0;
        }
        x += w + layout::gap;
        rowHeight = juce::jmax(rowHeight, h);
    }
    return y + rowHeight + margin;
}

void DevPanel::resized()
{
    viewport.setBounds(getLocalBounds());
    const int width = juce::jmax(200, viewport.getMaximumVisibleWidth());
    content.setSize(width, contentHeightFor(width - 2 * margin) + margin);
}

void DevPanel::layOutContent()
{
    auto area = content.getLocalBounds().reduced(margin);
    auto top = area.removeFromTop(topHeight);
    for (auto* row : { &modelRow, &irRow })
    {
        auto line = top.removeFromTop(34).reduced(0, 3);
        row->load.setBounds(line.removeFromLeft(120));
        line.removeFromLeft(6);
        row->clear.setBounds(line.removeFromLeft(60));
        line.removeFromLeft(10);
        (row == &modelRow ? styleDefaults : backKey).setBounds(line.removeFromRight(160));
        line.removeFromRight(10);
        row->info.setBounds(line);
    }
    meterReadout.setBounds(top.removeFromTop(22));
    tunerReadout.setBounds(top.removeFromTop(22));

    int x = area.getX(), y = area.getY(), rowHeight = 0;
    for (const auto& group : groups)
    {
        const int w = group->panel->preferredWidth(), h = group->panel->preferredHeight();
        if (x > area.getX() && x + w > area.getRight())
        {
            x = area.getX();
            y += rowHeight + layout::gap;
            rowHeight = 0;
        }
        group->panel->setBounds(x, y, w, h);
        x += w + layout::gap;
        rowHeight = juce::jmax(rowHeight, h);
    }
}
} // namespace umbriel::ui
