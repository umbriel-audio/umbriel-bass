// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CalibrationDialog.h"

namespace umbriel::ui
{
namespace
{
using State = CalibrationFlow::State;
constexpr int cardWidth = 460, cardHeight = 300, pad = 18;
constexpr int pickupsGroup = 4242;
} // namespace

CalibrationDialog::CalibrationDialog(UiModel& m, CalibrationFlow::Timing timing) : flow(m, timing)
{
    setTitle("Calibrate");
    setDescription("Calibrate your bass: pickups, loudest note, then optionally play normally");
    setWantsKeyboardFocus(true);
    setAlwaysOnTop(true);

    title.setText("Calibrate your bass", juce::dontSendNotification);
    title.setFont(juce::FontOptions(18.0f).withStyle("Bold"));
    for (auto* label : { &prompt, &status, &countdown })
    {
        label->setJustificationType(juce::Justification::topLeft);
        label->setMinimumHorizontalScale(1.0f);
    }
    countdown.setFont(juce::FontOptions(26.0f).withStyle("Bold"));
    countdown.setJustificationType(juce::Justification::centred);
    for (auto* c : std::initializer_list<juce::Component*> { &title, &prompt, &status, &countdown, &meter })
        addAndMakeVisible(*c);

    for (auto* b : { &passive, &active })
    {
        b->setClickingTogglesState(true);
        b->setRadioGroupId(pickupsGroup);
        addAndMakeVisible(*b);
    }
    passive.setTooltip("Passive pickups (no battery)");
    active.setTooltip("Active pickups (a preamp in the bass)");
    passive.setToggleState(true, juce::dontSendNotification);

    nameEditor.setTitle("Profile name");
    nameEditor.setText(CalibrationFlow::defaultName, false);
    nameEditor.setInputRestrictions(umbriel::state::BassProfile::maxNameLength);
    addChildComponent(nameEditor);

    meter.setTitle("Calibration input level");
    primary.onClick = [this] { primaryClicked(); };
    secondary.onClick = [this] { secondaryClicked(); };
    close.onClick = [this] { closeClicked(); };
    for (auto* b : { &primary, &secondary, &close })
        addAndMakeVisible(*b);

    flow.onStateChanged = [this] { refresh(); };
    refresh();
    startTimerHz(30);
}

CalibrationDialog::~CalibrationDialog()
{
    stopTimer();
    flow.onStateChanged = nullptr;
}

void CalibrationDialog::timerCallback()
{
    flow.tick();
    refresh();
}

void CalibrationDialog::refresh()
{
    const auto s = flow.getState();
    prompt.setText(flow.getPrompt(), juce::dontSendNotification);
    status.setText(flow.getStatusText(), juce::dontSendNotification);
    status.setColour(juce::Label::textColourId, tokenColour(*this, s == State::error ? Token::warning : Token::inkMuted));
    prompt.setColour(juce::Label::textColourId, tokenColour(*this, Token::ink));
    title.setColour(juce::Label::textColourId, tokenColour(*this, Token::accentStrong));

    const bool recording = s == State::recordingLoudest || s == State::recordingTake;
    const bool counting = s == State::countIn || recording;
    countdown.setVisible(counting);
    countdown.setText(counting ? juce::String(flow.getSecondsLeft(), 1) + " s" : juce::String(), juce::dontSendNotification);
    countdown.setColour(juce::Label::textColourId, tokenColour(*this, recording ? Token::accent : Token::inkMuted));
    meter.setVisible(counting);
    meter.setLevel(MeterBar::fromDb(flow.getLevelDb()));

    passive.setVisible(s == State::idle);
    active.setVisible(s == State::idle);
    nameEditor.setVisible(s == State::result);

    juce::String primaryText, secondaryText;
    switch (s)
    {
        case State::idle: primaryText = "Start"; break;
        case State::takePrompt: primaryText = "Record"; secondaryText = "Skip"; break;
        case State::recordingTake: secondaryText = "Skip"; break;
        case State::result: primaryText = "Save"; secondaryText = "Retry"; break;
        case State::error: primaryText = "Try again"; break;
        case State::saved: primaryText = "Done"; break;
        case State::countIn:
        case State::recordingLoudest:
        case State::analysingLoudest:
        case State::analysing: break;
    }
    primary.setButtonText(primaryText);
    primary.setVisible(primaryText.isNotEmpty());
    secondary.setButtonText(secondaryText);
    secondary.setVisible(secondaryText.isNotEmpty());
    close.setVisible(s != State::saved);
    repaint();
}

void CalibrationDialog::primaryClicked()
{
    switch (flow.getState())
    {
        case State::idle:
            flow.begin(active.getToggleState() ? umbriel::state::Pickups::active : umbriel::state::Pickups::passive);
            break;
        case State::takePrompt: flow.recordTake(); break;
        case State::result: flow.save(nameEditor.getText()); break;
        case State::error: flow.retry(); break;
        case State::saved: closeClicked(); return;
        default: break;
    }
    refresh();
}

void CalibrationDialog::secondaryClicked()
{
    switch (flow.getState())
    {
        case State::takePrompt:
        case State::recordingTake: flow.skipTake(); break;
        case State::result: flow.retry(); break;
        default: break;
    }
    refresh();
}

void CalibrationDialog::closeClicked()
{
    flow.cancel();
    if (onClose)
        onClose();
}

bool CalibrationDialog::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        closeClicked();
        return true;
    }
    return false;
}

juce::Rectangle<int> CalibrationDialog::cardBounds() const
{
    return getLocalBounds().withSizeKeepingCentre(juce::jmin(cardWidth, getWidth() - 20), juce::jmin(cardHeight, getHeight() - 20));
}

void CalibrationDialog::paint(juce::Graphics& g)
{
    g.fillAll(tokenColour(*this, Token::surfaceSunken).withAlpha(0.75f));
    const auto card = cardBounds().toFloat();
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillRoundedRectangle(card, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(card.reduced(0.5f), cornerRadius, 1.0f);
}

void CalibrationDialog::resized()
{
    auto area = cardBounds().reduced(pad);
    title.setBounds(area.removeFromTop(26));
    area.removeFromTop(6);
    prompt.setBounds(area.removeFromTop(40));
    auto buttons = area.removeFromBottom(30);
    close.setBounds(buttons.removeFromRight(90));
    buttons.removeFromRight(8);
    secondary.setBounds(buttons.removeFromRight(90));
    buttons.removeFromRight(8);
    primary.setBounds(buttons.removeFromRight(110));
    area.removeFromBottom(10);

    // The pickups choice (idle), the name (result) and the meter row (recording) share one row; only one shows.
    auto pickupsRow = area.withHeight(30);
    passive.setBounds(pickupsRow.removeFromLeft(100));
    pickupsRow.removeFromLeft(8);
    active.setBounds(pickupsRow.removeFromLeft(100));
    nameEditor.setBounds(passive.getBounds().withWidth(260));

    auto meterRow = area.removeFromTop(30);
    countdown.setBounds(meterRow.removeFromRight(90));
    meter.setBounds(meterRow.withSizeKeepingCentre(meterRow.getWidth(), 12));
    area.removeFromTop(6);
    status.setBounds(area);
}
} // namespace umbriel::ui
