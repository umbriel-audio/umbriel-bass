// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Widgets.h"

#include "Tone3000Dialog.h" // N22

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
    if (const auto* theme = themeOf(*this))
        return theme->drawSegmentedMeter(g, area, level, vertical, fill); // N3: segmented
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
    // N22: hidden until enableTone3000() (the capture card only).
    tone3000.setTitle(text + ": browse TONE3000");
    tone3000.onClick = [this] { openTone3000(); };
    addChildComponent(tone3000);
    tone3000Info.setFont(juce::FontOptions(11.0f));
    tone3000Info.setJustificationType(juce::Justification::centredLeft);
    tone3000Info.setMinimumHorizontalScale(0.7f);
    addChildComponent(tone3000Info);
    tone3000Link.setTitle(text + ": open the tone on TONE3000");
    tone3000Link.setTooltip("Opens the tone's page on tone3000.com in your browser");
    tone3000Link.setFont(juce::Font(juce::FontOptions(11.0f)), false, juce::Justification::centredRight);
    addChildComponent(tone3000Link);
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
    if (tone3000Model != nullptr)
        updateTone3000(); // N22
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
    if (tone3000Mark && tone3000Info.isVisible()) // N22: the compact mark beside the loaded tone's info
        Tone3000Brand::drawMark(g, tone3000Info.getBounds().withWidth(26).translated(-30, 0).toFloat(),
                                tokenColour(*this, Token::inkMuted));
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
    const bool tone3000Row = tone3000.isVisible(); // N22
    const int textRow = tone3000Row ? juce::jlimit(16, 22, area.getHeight() / 3) : 22;
    name.setBounds(area.removeFromTop(textRow));
    detail.setBounds(area.removeFromTop(textRow));
    if (tone3000Row)
    {
        area.removeFromTop(2);
        auto row = area.removeFromTop(juce::jmax(16, juce::jmin(22, area.getHeight())));
        tone3000.setBounds(row.removeFromLeft(tone3000.getActionText().isEmpty() ? 88 : 140));
        row.removeFromLeft(6);
        if (tone3000Link.isVisible())
            tone3000Link.setBounds(row.removeFromRight(108));
        if (tone3000Mark)
            row.removeFromLeft(30);
        tone3000Info.setBounds(row);
    }
}

// ---- N22: TONE3000 on the capture card -----------------------------------------------------------------------
SlotView::~SlotView()
{
    *detailsSelf = nullptr;
    detailsRequest.cancel();
    tone3000Dialog.reset();
}

void SlotView::enableTone3000(UiModel& model, UiModel::Slot slot)
{
    tone3000Model = &model;
    tone3000Slot = slot;
    tone3000.setVisible(true);
    tone3000Info.setVisible(true);
    updateTone3000();
    resized();
}

void SlotView::updateTone3000()
{
    auto& m = *tone3000Model;
    const bool configured = m.isTone3000Configured();
    const auto recovery = m.getTone3000Recovery(tone3000Slot);
    const auto info = m.getTone3000Info(tone3000Slot);
    const bool signedIn = configured && (recovery.available || (info.toneId != 0 && !info.hasDetails))
                          && m.isTone3000SignedIn();

    const juce::String actionText = recovery.available ? (signedIn ? "Download again" : "Sign in to restore") : "";
    const bool layoutChanged = actionText.isEmpty() != tone3000.getActionText().isEmpty();
    tone3000.setActionText(actionText);
    tone3000.setEnabled(configured);
    tone3000.setTitle(caption + (recovery.available ? ": " + actionText + " from TONE3000" : juce::String(": browse TONE3000")));
    tone3000.setTooltip(!configured          ? "TONE3000 isn't configured in this build"
                        : !recovery.available ? "Browse TONE3000 for a capture"
                        : signedIn            ? "Download this session's TONE3000 model again"
                                              : "Sign in to TONE3000 to download this session's model again");

    juce::String text;
    juce::String url;
    if (info.toneId != 0)
    {
        juce::StringArray parts;
        for (const auto& p : { info.title, info.creator.isNotEmpty() ? "by " + info.creator : juce::String(), info.gear,
                               info.format })
            if (p.isNotEmpty())
                parts.add(p);
        text = info.hasDetails ? parts.joinIntoString("  -  ")
                               : "TONE3000 tone " + juce::String(info.toneId)
                                     + (info.modelName.isNotEmpty() ? ": " + info.modelName : juce::String());
        if (Tone3000Brand::isTonePageUrl(info.url))
            url = info.url;
    }
    else if (recovery.available)
    {
        text = "From TONE3000 (tone " + juce::String(recovery.toneId) + "), not on this computer.";
    }
    const bool mark = text.isNotEmpty();
    // Said inline, not only in the tooltip: a plugin editor in a host has no TooltipWindow to show it.
    if (!configured && (text.isEmpty() || recovery.available))
        text = (text.isEmpty() ? juce::String() : text + " ") + "TONE3000 isn't configured in this build.";
    tone3000Info.setText(text, juce::dontSendNotification);
    tone3000Info.setTooltip(text);
    tone3000Info.setColour(juce::Label::textColourId, tokenColour(*this, Token::inkMuted));
    if (url.isNotEmpty())
        tone3000Link.setURL(juce::URL(url));
    const bool linkChanged = tone3000Link.isVisible() != url.isNotEmpty() || tone3000Mark != mark;
    tone3000Link.setVisible(url.isNotEmpty());
    tone3000Mark = mark;
    if (layoutChanged || linkChanged)
    {
        resized();
        repaint();
    }

    // A restored session's tone has only its ids: fetch the details once (signed in only; never without a key).
    if (info.toneId != 0 && !info.hasDetails && signedIn && detailsRequestedFor != info.toneId)
        if (auto* service = m.getTone3000Service())
        {
            detailsRequestedFor = info.toneId;
            detailsRequest = service->fetchTone(info.toneId,
                                                [weak = std::weak_ptr<SlotView*>(detailsSelf)](umbriel::net::ToneResult result)
                                                {
                                                    const auto alive = weak.lock();
                                                    if (alive == nullptr || *alive == nullptr || !result.ok())
                                                        return;
                                                    auto& view = **alive;
                                                    view.tone3000Model->setTone3000Details(view.tone3000Slot, result.tone);
                                                    view.updateTone3000();
                                                });
        }
}

void SlotView::openTone3000()
{
    if (tone3000Model == nullptr)
        return;
    tone3000Dialog.reset();
    tone3000Dialog = std::make_unique<Tone3000Dialog>(*tone3000Model, tone3000Slot);
    tone3000Dialog->onClose = [safe = juce::Component::SafePointer<SlotView>(this)]
    {
        // Not from inside the dialog's own callback: it is deleted on the next message.
        juce::MessageManager::callAsync([safe]
                                        {
                                            if (safe != nullptr)
                                                safe->closeTone3000();
                                        });
    };
    Tone3000Dialog::present(*tone3000Dialog, *this);
    if (tone3000Model->getTone3000Recovery(tone3000Slot).available)
        tone3000Dialog->getFlow().restore();
    else
        tone3000Dialog->getFlow().browse();
}

void SlotView::closeTone3000()
{
    tone3000Dialog.reset();
    if (tone3000Model != nullptr)
        update(tone3000Model->getSlotInfo(tone3000Slot));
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
