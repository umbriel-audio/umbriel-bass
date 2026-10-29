// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Widgets.h"

namespace umbriel::ui
{
// ---- MeterBar ------------------------------------------------------------------------------------------------
MeterBar::MeterBar(bool isVertical, Token fillToken) : vertical(isVertical), fill(fillToken)
{
    setInterceptsMouseClicks(false, false);
}

float MeterBar::fromDb(float db, float floorDb)
{
    return juce::jlimit(0.0f, 1.0f, (db - floorDb) / -floorDb);
}

void MeterBar::setLevel(float normalised)
{
    normalised = juce::jlimit(0.0f, 1.0f, normalised);
    // Below a pixel's worth of change there's nothing to redraw.
    const float extent = (float) juce::jmax(1, vertical ? getHeight() : getWidth());
    if (std::abs(normalised - level) * extent < 0.5f)
        return;
    level = normalised;
    repaint();
}

void MeterBar::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    g.setColour(tokenColour(*this, Token::surfaceSunken));
    g.fillRoundedRectangle(area, 2.0f);
    const auto lit = vertical ? area.withTrimmedTop(area.getHeight() * (1.0f - level))
                              : area.withWidth(area.getWidth() * level);
    g.setColour(tokenColour(*this, vertical && level > 0.95f ? Token::meterHot : fill));
    g.fillRoundedRectangle(lit, 2.0f);
}

// ---- Lamp ----------------------------------------------------------------------------------------------------
Lamp::Lamp(const juce::String& text, Token onToken) : caption(text), onColour(onToken)
{
    setInterceptsMouseClicks(false, false);
}

void Lamp::setOn(bool on)
{
    if (on == lit)
        return;
    lit = on;
    repaint();
}

void Lamp::setCaption(const juce::String& text)
{
    if (text == caption)
        return;
    caption = text;
    repaint();
}

void Lamp::paint(juce::Graphics& g)
{
    auto area = getLocalBounds();
    const auto dot = area.removeFromLeft(14).withSizeKeepingCentre(10, 10).toFloat();
    g.setColour(lit ? tokenColour(*this, onColour) : tokenColour(*this, Token::surfaceSunken));
    g.fillEllipse(dot);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawEllipse(dot, 1.0f);
    area.removeFromLeft(4);
    g.setColour(tokenColour(*this, lit ? Token::ink : Token::inkMuted));
    g.setFont(juce::FontOptions(13.0f));
    g.drawText(caption, area, juce::Justification::centredLeft, true);
}

// ---- ModulePanel ---------------------------------------------------------------------------------------------
ModulePanel::ModulePanel(const juce::String& text, int numColumns) : title(text), columns(numColumns)
{
    setTitle(text);
}

void ModulePanel::addCell(juce::Component& cell, int columnSpan)
{
    cells.push_back({ &cell, columnSpan });
    addAndMakeVisible(cell);
}

void ModulePanel::addHeaderButton(juce::TextButton& button)
{
    headerButtons.push_back(&button);
    addAndMakeVisible(button);
}

int ModulePanel::preferredWidth() const
{
    return columns * layout::cellWidth + 2 * layout::padding;
}

int ModulePanel::preferredHeight() const
{
    int slots = 0;
    for (const auto& cell : cells)
        slots += cell.span;
    const int rows = juce::jmax(1, (slots + columns - 1) / columns);
    return layout::titleHeight + rows * layout::cellHeight + layout::padding;
}

void ModulePanel::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(area, cornerRadius, 1.0f);
    g.setColour(tokenColour(*this, Token::accentStrong));
    g.setFont(juce::FontOptions(14.0f).withStyle("Bold"));
    g.drawText(title, getLocalBounds().reduced(layout::padding, 0).removeFromTop(layout::titleHeight),
               juce::Justification::centredLeft);
}

void ModulePanel::resized()
{
    auto header = getLocalBounds().reduced(layout::padding, 0).removeFromTop(layout::titleHeight).reduced(0, 3);
    for (auto it = headerButtons.rbegin(); it != headerButtons.rend(); ++it)
    {
        (*it)->setBounds(header.removeFromRight(juce::jmax(64, (*it)->getBestWidthForHeight(header.getHeight()))));
        header.removeFromRight(4);
    }

    const auto inner = getLocalBounds().reduced(layout::padding, 0).withTrimmedTop(layout::titleHeight);
    const int cellWidth = columns > 0 ? inner.getWidth() / columns : inner.getWidth();
    int slot = 0;
    for (const auto& cell : cells)
    {
        int column = slot % columns;
        if (column + cell.span > columns) // don't split a wide cell across rows
        {
            slot += columns - column;
            column = 0;
        }
        const int row = slot / columns;
        cell.component->setBounds(inner.getX() + column * cellWidth, inner.getY() + row * layout::cellHeight,
                                  cellWidth * cell.span, layout::cellHeight);
        slot += cell.span;
    }
}

// ---- SlotView ------------------------------------------------------------------------------------------------
SlotView::SlotView(const juce::String& text) : caption(text)
{
    setTitle(text);
    for (auto* label : { &name, &detail })
    {
        label->setJustificationType(juce::Justification::centredLeft);
        label->setMinimumHorizontalScale(0.7f);
        addAndMakeVisible(*label);
    }
    name.setFont(juce::FontOptions(14.0f).withStyle("Bold"));
    detail.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(load);
    addAndMakeVisible(clear);
    update({});
}

void SlotView::update(const UiModel::SlotInfo& info)
{
    using State = UiModel::SlotState;
    state = info.state;
    name.setText(info.state == State::empty ? juce::String("Empty") : info.name, juce::dontSendNotification);
    detail.setText(info.state == State::empty ? juce::String("No file loaded") : info.detail,
                   juce::dontSendNotification);
    detail.setTooltip(info.detail);
    load.setButtonText(info.state == State::missing ? "Locate..." : "Load...");
    clear.setEnabled(info.state != State::empty);
    name.setColour(juce::Label::textColourId,
                   tokenColour(*this, info.state == State::missing ? Token::warning
                                      : info.state == State::empty ? Token::inkMuted
                                                                   : Token::ink));
    detail.setColour(juce::Label::textColourId, tokenColour(*this, Token::inkMuted));
}

void SlotView::paint(juce::Graphics& g)
{
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.setFont(juce::FontOptions(12.0f));
    g.drawText(caption, getLocalBounds().removeFromTop(16), juce::Justification::centredLeft);
}

void SlotView::resized()
{
    auto area = getLocalBounds();
    area.removeFromTop(16);
    auto buttons = area.removeFromRight(76);
    load.setBounds(buttons.removeFromTop(24));
    buttons.removeFromTop(4);
    clear.setBounds(buttons.removeFromTop(24));
    area.removeFromRight(6);
    name.setBounds(area.removeFromTop(22));
    detail.setBounds(area.removeFromTop(22));
}

// ---- SlotLoader ----------------------------------------------------------------------------------------------
void SlotLoader::choose(UiModel::Slot slot, std::function<void()> onDone)
{
    const bool isModel = slot == UiModel::Slot::model;
    chooser = std::make_unique<juce::FileChooser>(isModel ? "Choose a NAM capture" : "Choose a cab IR", juce::File(),
                                                  isModel ? "*.nam" : "*.wav");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [this, slot, onDone = std::move(onDone)](const juce::FileChooser& fc)
                         {
                             const auto file = fc.getResult();
                             if (file == juce::File())
                                 return;
                             const auto error = model.loadFile(slot, file);
                             if (error.isNotEmpty())
                                 juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                        "Couldn't load file", error);
                             if (onDone)
                                 onDone();
                         });
}

juce::String drawerButtonText(const UiModel& model, const juce::String& text, const juce::StringArray& ids)
{
    for (const auto& id : ids)
        if (!model.isAtDefault(id))
            return text + juce::String(juce::CharPointer_UTF8(" \xe2\x80\xa2"));
    return text;
}
} // namespace umbriel::ui
