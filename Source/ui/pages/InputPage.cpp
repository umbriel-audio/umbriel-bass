// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
juce::String dbText(float db) { return db <= -59.5f ? juce::String("-inf") : juce::String(juce::roundToInt(db)) + " dB"; }
} // namespace

// Input (N3-coverage §5, G1/G2): Trim + meter; Calibration: profile picker, status line, CALIBRATE / CALIBRATE AGAIN;
// Filters: Sub HPF (4 keys) and the always-on DC block. Graph: input level with the calibrated loudest note.
InputPage::InputPage(UiModel& m)
    : StationPage(m, Station::input, "trim, calibration and the sub filter"),
      inputGraph("INPUT LEVEL", "after Trim; the line is your loudest note", -60.0f, 0.0f, false, dbText)
{
    auto& trim = bind(pid::input, "Trim", style::KnobSize::large);
    meter.setTitle("Input level");
    addSection("Level", { item(trim), item(meter, 16, 128) });

    profiles.setTitle("Bass profile");
    profiles.setTooltip("The bass profile this machine uses (profiles are per machine, never in sessions or rigs)");
    profiles.onChange = [this]
    {
        const int index = profiles.getSelectedItemIndex();
        if (index == profileIds.size()) // "Calibrate new bass..."
        {
            rebuildProfiles();
            model.requestCalibration();
            return;
        }
        if (juce::isPositiveAndBelow(index, profileIds.size()) && profileIds[index] != model.getActiveProfileId())
            if (const auto error = model.selectProfile(profileIds[index]); error.isNotEmpty())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Couldn't switch bass", error);
        tickSlow();
    };
    status.setFont(juce::FontOptions(14.0f));
    status.setJustificationType(juce::Justification::topLeft);
    status.setMinimumHorizontalScale(1.0f);
    calibrate.setTitle("Calibrate");
    calibrate.onClick = [this] { model.requestCalibration(); };
    style::setKeyKind(calibrate, style::KeyKind::key);
    auto& calibration = make<Cell>();
    calibration.addAndMakeVisible(profiles);
    calibration.addAndMakeVisible(status);
    calibration.addAndMakeVisible(calibrate);
    calibration.layout = [this](juce::Rectangle<int> r)
    {
        profiles.setBounds(r.removeFromTop(30));
        r.removeFromTop(6);
        calibrate.setBounds(r.removeFromBottom(32).removeFromLeft(180));
        status.setBounds(r);
    };
    addSection("Calibration", { item(calibration, 340, 128) });

    auto& sub = keys(pid::subHpf, "Sub HPF", 66, 32);
    auto& dc = note("DC block always on", 13);
    auto& filters = make<Cell>();
    filters.addAndMakeVisible(sub);
    filters.addAndMakeVisible(dc);
    filters.layout = [sp = &sub, dp = &dc](juce::Rectangle<int> r)
    {
        sp->setBounds(r.removeFromLeft(sp->preferredWidth()));
        r.removeFromLeft(16);
        dp->setBounds(r.withTrimmedTop(26));
    };
    addSection("Filters", { item(filters, 480, sub.preferredHeight()) });

    inputGraph.setLineToken(Token::meterLow);
    setGraph(inputGraph);
    rebuildProfiles();
    tickSlow();
}

void InputPage::rebuildProfiles()
{
    const auto list = model.listProfiles();
    juce::StringArray names, ids;
    names.add("No bass profile");
    ids.add({});
    for (const auto& p : list)
    {
        names.add(p.name + (p.calibrated ? juce::String() : juce::String(" (not calibrated)")));
        ids.add(p.id);
    }
    const auto key = names.joinIntoString("\n") + "|" + model.getActiveProfileId();
    if (key != shownProfiles)
    {
        shownProfiles = key;
        profileIds = ids;
        profiles.clear(juce::dontSendNotification);
        profiles.addItemList(names, 1);
        profiles.addItem("Calibrate new bass...", names.size() + 1);
    }
    // Always: the picker shows the active profile, never "Calibrate new bass..." or a pick that didn't take.
    const int active = juce::jmax(0, profileIds.indexOf(model.getActiveProfileId()));
    if (profiles.getSelectedItemIndex() != active)
        profiles.setSelectedItemIndex(active, juce::dontSendNotification);
}

void InputPage::update(bool slow)
{
    const auto& r = model.getReadings();
    meter.setLevel(MeterBar::fromDb(r.inputDb));
    inputGraph.push(r.inputDb);
    if (!slow)
        return;
    rebuildProfiles();
    const auto s = model.getCalibrationStatus();
    const auto text = UiModel::describeCalibration(s);
    if (status.getText() != text)
        status.setText(text, juce::dontSendNotification);
    status.setColour(juce::Label::textColourId, tokenColour(*this, s.calibrated ? Token::ink : Token::inkMuted));
    const juce::String key = s.calibrated ? "CALIBRATE AGAIN" : "CALIBRATE";
    if (calibrate.getButtonText() != key)
        calibrate.setButtonText(key);
    calibrate.setColour(juce::TextButton::textColourOffId, tokenColour(*this, s.calibrated ? Token::ink : Token::accentStrong));
    calibrate.setTooltip(s.calibrated ? "Calibrate again, or calibrate another bass"
                                      : "Calibrate takes under a minute: play your loudest note");
    inputGraph.setMarker((float) s.loudestPeakDb, s.calibrated ? "your loudest note" : "assumed loudest note (-12 dBFS)");
}
} // namespace umbriel::ui
