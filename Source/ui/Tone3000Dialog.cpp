// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Tone3000Dialog.h"

namespace umbriel::ui
{
namespace
{
using Stage = Tone3000Flow::Stage;
constexpr int cardWidth = 480, cardHeight = 320, pad = 18;

juce::String joinNonEmpty(const juce::StringArray& parts, const juce::String& separator)
{
    juce::StringArray kept;
    for (const auto& p : parts)
        if (p.trim().isNotEmpty())
            kept.add(p.trim());
    return kept.joinIntoString(separator);
}

juce::String modelLabel(const umbriel::net::Model& m)
{
    auto text = m.name.isNotEmpty() ? m.name : "Model " + juce::String(m.id);
    juce::StringArray tags;
    if (m.architectureVersion.trim() == "2")
        tags.add("A2");
    else if (m.architectureVersion.trim() == "1")
        tags.add("A1");
    if (m.size.isNotEmpty())
        tags.add(m.size);
    return tags.isEmpty() ? text : text + " (" + tags.joinIntoString(", ") + ")";
}
} // namespace

Tone3000Dialog::Tone3000Dialog(UiModel& m, UiModel::Slot slot) : flow(m, slot)
{
    setTitle(Tone3000Brand::name);
    setDescription("Load a capture from TONE3000");
    setWantsKeyboardFocus(true);
    setAlwaysOnTop(true);

    title.setFont(juce::FontOptions(18.0f).withStyle("Bold"));
    for (auto* label : { &body, &details })
    {
        label->setJustificationType(juce::Justification::topLeft);
        label->setMinimumHorizontalScale(1.0f);
    }
    details.setFont(juce::FontOptions(13.0f));
    for (auto* c : std::initializer_list<juce::Component*> { &title, &body, &details })
        addAndMakeVisible(*c);
    modelBox.setTitle("TONE3000 model");
    modelBox.onChange = [this] { flow.chooseModel(modelBox.getSelectedItemIndex()); };
    addChildComponent(modelBox);
    progressBar.setTitle("Download progress");
    addChildComponent(progressBar);
    toneLink.setTitle("Open on TONE3000");
    toneLink.setTooltip("Opens the tone's page on tone3000.com in your browser");
    addChildComponent(toneLink);
    primary.onClick = [this] { primaryClicked(); };
    close.onClick = [this] { closeClicked(); };
    addChildComponent(primary);
    addAndMakeVisible(close);

    flow.onChange = [this] { refresh(); };
    refresh();
}

Tone3000Dialog::~Tone3000Dialog()
{
    flow.onChange = nullptr;
}

void Tone3000Dialog::refresh()
{
    const auto stage = flow.getStage();
    const auto purpose = flow.getPurpose();
    title.setText(stage == Stage::splash ? juce::String("Umbriel works with TONE3000")
                  : purpose == Tone3000Flow::Purpose::signIn ? juce::String("Sign in to TONE3000")
                  : purpose == Tone3000Flow::Purpose::restore ? juce::String("Restore from TONE3000")
                                                              : juce::String("Load from TONE3000"),
                  juce::dontSendNotification);
    body.setText(flow.getStatusText(), juce::dontSendNotification);

    const auto& tone = flow.getTone();
    const bool showTone = tone.id != 0 && (stage == Stage::choosingModel || stage == Stage::downloading || stage == Stage::done);
    if (showTone)
    {
        auto text = joinNonEmpty({ tone.title, joinNonEmpty({ tone.gear, tone.format }, " / "),
                                   tone.creator.name().isNotEmpty() ? "by " + tone.creator.name() : juce::String() },
                                 "  -  ");
        if (tone.license.isNotEmpty())
            text << "\nLicence: " << tone.license;
        if (tone.description.isNotEmpty())
            text << "\n" << tone.description.substring(0, 280);
        details.setText(text, juce::dontSendNotification);
    }
    else
    {
        details.setText({}, juce::dontSendNotification);
    }
    const bool link = showTone && Tone3000Brand::isTonePageUrl(tone.url);
    if (link)
        toneLink.setURL(juce::URL(tone.url));
    toneLink.setVisible(link);

    const bool choosing = stage == Stage::choosingModel;
    if (choosing)
    {
        modelBox.clear(juce::dontSendNotification);
        const auto& models = flow.getModels();
        for (size_t i = 0; i < models.size(); ++i)
            modelBox.addItem(modelLabel(models[i]), (int) i + 1);
        modelBox.setSelectedItemIndex(flow.getChosenModel(), juce::dontSendNotification);
    }
    modelBox.setVisible(choosing);

    const bool downloading = stage == Stage::downloading;
    progress = flow.getBytesTotal() > 0 ? (double) flow.getBytesReceived() / (double) flow.getBytesTotal() : -1.0;
    progressBar.setVisible(downloading);

    juce::String primaryText;
    switch (stage)
    {
        case Stage::splash: primaryText = "Continue to TONE3000"; break;
        case Stage::choosingModel: primaryText = "Download"; break;
        case Stage::failed:
            primaryText = flow.canFindReplacement() ? "Find a replacement"
                          : flow.getError() == umbriel::net::T3kError::notConfigured ? juce::String()
                                                                                     : "Try again";
            break;
        default: break;
    }
    primary.setButtonText(primaryText);
    primary.setTitle(primaryText);
    primary.setVisible(primaryText.isNotEmpty());
    const bool finished = stage == Stage::done || stage == Stage::failed || stage == Stage::idle;
    close.setButtonText(finished ? "Close" : "Cancel");
    close.setTitle(close.getButtonText());
    resized();
    repaint();

    if (stage == Stage::idle && !closing && onClose)
    {
        closing = true;
        onClose();
    }
}

void Tone3000Dialog::primaryClicked()
{
    switch (flow.getStage())
    {
        case Stage::splash: flow.continueFromSplash(); break;
        case Stage::choosingModel: flow.startDownload(); break;
        case Stage::failed:
            if (flow.canFindReplacement())
                flow.findReplacement();
            else
                flow.retry();
            break;
        default: break;
    }
}

void Tone3000Dialog::closeClicked()
{
    flow.onChange = nullptr;
    flow.cancel();
    if (!closing && onClose)
    {
        closing = true;
        onClose();
    }
}

bool Tone3000Dialog::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        closeClicked();
        return true;
    }
    return false;
}

juce::Rectangle<int> Tone3000Dialog::cardBounds() const
{
    return getLocalBounds().withSizeKeepingCentre(juce::jmin(cardWidth, getWidth() - 20),
                                                  juce::jmin(cardHeight, getHeight() - 20));
}

void Tone3000Dialog::paint(juce::Graphics& g)
{
    g.fillAll(tokenColour(*this, Token::surfaceSunken).withAlpha(0.75f));
    const auto card = cardBounds().toFloat();
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillRoundedRectangle(card, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(card.reduced(0.5f), cornerRadius, 1.0f);
    // The wordmark at the entry point, and the attribution TONE3000 asks for.
    auto inner = cardBounds().reduced(pad).toFloat();
    Tone3000Brand::drawWordmark(g, inner.removeFromTop(22.0f).removeFromRight(130.0f), tokenColour(*this, Token::ink),
                                juce::Justification::centredRight);
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.setFont(juce::FontOptions(11.0f));
    g.drawText(Tone3000Brand::poweredBy(), cardBounds().reduced(pad).removeFromBottom(30).removeFromLeft(150),
               juce::Justification::centredLeft);
}

void Tone3000Dialog::resized()
{
    auto area = cardBounds().reduced(pad);
    title.setBounds(area.removeFromTop(26).withTrimmedRight(140));
    area.removeFromTop(6);
    auto buttons = area.removeFromBottom(30);
    close.setBounds(buttons.removeFromRight(90));
    buttons.removeFromRight(8);
    primary.setBounds(buttons.removeFromRight(150));
    area.removeFromBottom(10);
    body.setBounds(area.removeFromTop(64));
    if (modelBox.isVisible())
    {
        modelBox.setBounds(area.removeFromBottom(28));
        area.removeFromBottom(6);
    }
    if (progressBar.isVisible())
    {
        progressBar.setBounds(area.removeFromBottom(20));
        area.removeFromBottom(6);
    }
    if (toneLink.isVisible())
    {
        toneLink.setBounds(area.removeFromBottom(20).removeFromLeft(140));
        area.removeFromBottom(4);
    }
    details.setBounds(area);
}

void Tone3000Dialog::present(Tone3000Dialog& dialog, juce::Component& anchor)
{
    juce::Component* host = anchor.findParentComponentOfClass<juce::AudioProcessorEditor>();
    if (host == nullptr)
        host = &anchor;
    host->addAndMakeVisible(dialog);
    dialog.setBounds(host->getLocalBounds());
    dialog.toFront(true);
}
} // namespace umbriel::ui
