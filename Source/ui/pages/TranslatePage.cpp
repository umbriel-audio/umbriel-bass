// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Pages.h"

#include "../MainPanel.h" // the component IDs the panel looks the Phone preview up by

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
} // namespace

// Translate (N3 as drawn; N3-coverage §5, P3/P8/P12, T1-T3): no ON key (Amount 0 % is off); Amount (big), Range,
// Character; MONITOR: the Phone preview, hold to listen (on only while held: off on release, focus loss, when the page
// hides and when it is destroyed; never saved), the honest note that it affects the output while on, and "audible on
// phone". Graph: the preview's phone speaker, with what a phone can't play shaded.
TranslatePage::TranslatePage(UiModel& m) : StationPage(m, Station::translate, "helps the low end read on small speakers")
{
    auto& amount = bind(pid::translateAmount, "Amount", style::KnobSize::large);
    auto& range = bind(pid::translateRange, "Range");
    auto& character = bind(pid::translateCharacter, "Character");
    auto& listens = note("listens to the clean band,\nadds after EQ", 13);
    addSection("", { item(amount), item(range), item(character), item(listens, 170, 60) });

    phoneKey.setComponentID(MainPanel::phonePreviewId);
    phoneNote.setComponentID(MainPanel::phoneWarningId);
    phoneKey.setTitle("Phone preview");
    phoneKey.setDescription("Hold to hear the output through a phone-speaker simulation. It affects the output while "
                            "held, so the host records it too. Never saved.");
    phoneKey.setTooltip("Hold to listen through a phone speaker. It affects the output while held.");
    phoneKey.onHoldChanged = [this](bool on)
    {
        model.setPhonePreview(on);
        showNote();
    };
    phoneReadout.setFont(juce::FontOptions(20.0f));
    phoneReadout.setJustificationType(juce::Justification::centredLeft);
    phoneMeter.setTitle("Audible on phone");
    phoneNote.setFont(juce::FontOptions(13.0f));
    phoneNote.setJustificationType(juce::Justification::topLeft);
    phoneNote.setMinimumHorizontalScale(1.0f);
    auto& monitor = make<Cell>();
    for (auto* c : { (juce::Component*) &phoneKey, (juce::Component*) &phoneReadout, (juce::Component*) &phoneMeter,
                     (juce::Component*) &phoneNote })
        monitor.addAndMakeVisible(*c);
    monitor.layout = [this](juce::Rectangle<int> r)
    {
        auto left = r.removeFromLeft(210);
        phoneKey.setBounds(left.removeFromTop(40));
        left.removeFromTop(4);
        phoneNote.setBounds(left);
        r.removeFromLeft(18);
        phoneReadout.setBounds(r.removeFromTop(34));
        phoneMeter.setBounds(r.removeFromTop(8));
    };
    addSection("Monitor", { item(monitor, 520, 84) });
    setLeftWidth(560);
    setGraph(phoneGraph);
    showNote();
    tickSlow();
}

TranslatePage::~TranslatePage()
{
    phoneKey.release(); // a page closing mid-hold turns the preview off
}

// Visible on the page (a plugin editor shows no tooltips): it affects the output; while on, in the warning colour.
void TranslatePage::showNote()
{
    const bool on = phoneKey.isHeld();
    const juce::String text = on ? "ON: changes the output and renders" : "Hold to listen. Affects the output while on";
    if (phoneNote.getText() != text)
        phoneNote.setText(text, juce::dontSendNotification);
    phoneNote.setColour(juce::Label::textColourId, tokenColour(*this, on ? Token::warning : Token::inkMuted));
}

void TranslatePage::update(bool slow)
{
    if (!slow)
        return;
    const float audible = model.getPhoneAudibility();
    phoneMeter.setLevel(audible);
    const auto text = juce::String(juce::roundToInt(100.0f * audible)) + " % audible on phone";
    if (phoneReadout.getText() != text)
        phoneReadout.setText(text, juce::dontSendNotification);
    phoneGraph.set(model.getValue(pid::translateRange), model.getValue(pid::splitFreq), model.getValue(pid::translateAmount));
    showNote();
}
} // namespace umbriel::ui
