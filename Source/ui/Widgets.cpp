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
    setTitle(text);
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
    setTitle(text);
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
    // Tab order: the cells in the order they were added, then the title-bar buttons (Advanced, ...).
    cell.setExplicitFocusOrder((int) cells.size());
    addAndMakeVisible(cell);
}

void ModulePanel::addHeaderButton(juce::TextButton& button)
{
    headerButtons.push_back(&button);
    button.setExplicitFocusOrder(1000 + (int) headerButtons.size());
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
    load.setTitle(text + ": load a file");
    clear.setTitle(text + ": clear");
    addAndMakeVisible(load);
    addChildComponent(action);
    addAndMakeVisible(clear);
    update({});
}

void SlotView::update(const UiModel::SlotInfo& info)
{
    using State = UiModel::SlotState;
    const bool badgeChanged = (state == State::changed) != (info.state == State::changed);
    state = info.state;
    name.setText(info.state == State::empty ? juce::String("Empty") : info.name, juce::dontSendNotification);
    const auto status = info.state == State::empty ? juce::String("No file loaded") : info.detail;
    detail.setText(info.note.isNotEmpty() ? info.note : status, juce::dontSendNotification);
    detail.setTooltip(info.note.isNotEmpty() ? info.note + " " + status : status);

    const bool locate = UiModel::needsLocate(info.state);
    load.setButtonText(locate ? "Locate..." : "Load...");
    load.setTitle(caption + (locate ? ": locate the session's file" : ": load a file"));
    load.setTooltip(locate ? "Find the file this session was saved with" : juce::String());
    const bool canReconnect = info.state == State::missing || info.state == State::failed;
    action.setVisible(canReconnect || info.state == State::changed);
    action.setButtonText(info.state == State::changed ? "Use this file" : "Reconnect");
    action.setTitle(caption + ": " + action.getButtonText());
    action.setTooltip(info.state == State::changed
                          ? "Keep playing the file at the saved path and make it the session's file"
                          : "Look for the session's file again (after plugging a drive back in)");
    clear.setEnabled(info.state != State::empty);
    const bool warn = locate || info.note.isNotEmpty();
    name.setColour(juce::Label::textColourId,
                   tokenColour(*this, warn ? Token::warning : info.state == State::empty ? Token::inkMuted : Token::ink));
    detail.setColour(juce::Label::textColourId, tokenColour(*this, info.note.isNotEmpty() ? Token::warning
                                                                                            : Token::inkMuted));
    setDescription(info.state == State::changed ? "Changed since the session was saved" : juce::String());
    if (badgeChanged)
    {
        resized();
        repaint();
    }
}

void SlotView::paint(juce::Graphics& g)
{
    auto top = getLocalBounds().removeFromTop(16);
    g.setColour(tokenColour(*this, Token::inkMuted));
    g.setFont(juce::FontOptions(12.0f));
    g.drawText(caption, top, juce::Justification::centredLeft);
    if (isChangedBadgeShown())
    {
        const auto badge = top.withTrimmedLeft(juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), caption) + 8)
                               .withWidth(62)
                               .reduced(0, 1)
                               .toFloat();
        g.setColour(tokenColour(*this, Token::warning));
        g.fillRoundedRectangle(badge, 3.0f);
        g.setColour(tokenColour(*this, Token::surfaceRaised));
        g.setFont(juce::FontOptions(11.0f).withStyle("Bold"));
        g.drawText("CHANGED", badge, juce::Justification::centred);
    }
}

void SlotView::resized()
{
    auto area = getLocalBounds();
    area.removeFromTop(16);
    auto buttons = area.removeFromRight(84);
    const int rows = action.isVisible() ? 3 : 2;
    const int gap = 4, rowHeight = juce::jmin(24, (buttons.getHeight() - (rows - 1) * gap) / rows);
    load.setBounds(buttons.removeFromTop(rowHeight));
    if (action.isVisible())
    {
        buttons.removeFromTop(gap);
        action.setBounds(buttons.removeFromTop(rowHeight));
    }
    buttons.removeFromTop(gap);
    clear.setBounds(buttons.removeFromTop(rowHeight));
    area.removeFromRight(6);
    name.setBounds(area.removeFromTop(22));
    detail.setBounds(area.removeFromTop(22));
}

// ---- SlotLoader ----------------------------------------------------------------------------------------------
void SlotLoader::choose(UiModel::Slot slot, std::function<void()> onDone)
{
    const bool isModel = slot == UiModel::Slot::model;
    const bool locating = UiModel::needsLocate(model.getSlotInfo(slot).state);
    chooser = std::make_unique<juce::FileChooser>(locating ? (isModel ? "Locate the session's capture" : "Locate the session's cab IR")
                                                           : (isModel ? "Choose a NAM capture" : "Choose a cab IR"),
                                                  juce::File(), isModel ? "*.nam" : "*.wav");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [this, slot, locating, onDone = std::move(onDone)](const juce::FileChooser& fc)
                         {
                             const auto file = fc.getResult();
                             if (file == juce::File())
                                 return;
                             const auto error = locating ? model.relink(slot, file) : model.loadFile(slot, file);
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
