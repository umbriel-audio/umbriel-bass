// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MainPanel.h"

#include <tuple>

namespace umbriel::ui
{
namespace
{
constexpr int margin = 20, gap = 8;
constexpr float accentFade = 240.0f; // how far past the tab the accent runs along the page's edge

void collectBoundControls(const juce::Component& root, std::vector<BoundControl*>& out)
{
    for (auto* child : root.getChildren())
    {
        if (auto* control = dynamic_cast<BoundControl*>(child))
            out.push_back(control);
        collectBoundControls(*child, out);
    }
}

juce::Component* findById(const juce::Component& root, const juce::String& id)
{
    for (auto* child : root.getChildren())
    {
        if (child->getComponentID() == id)
            return child;
        if (auto* found = findById(*child, id))
            return found;
    }
    return nullptr;
}

// A quarter turn from the path's current point to `end`, around `corner`.
void turnTo(juce::Path& path, juce::Point<float> corner, juce::Point<float> end)
{
    constexpr float k = 0.5523f;
    const auto start = path.getCurrentPosition();
    path.cubicTo(start + (corner - start) * k, end + (corner - end) * k, end);
}

// The page well with the selected station's tab rising out of its top edge, as one closed outline: from the page's
// top edge up around the tab and back, then around the page. A tab within a fillet of the page's side (Input, Output)
// runs straight up from that side instead of stepping in.
juce::Path makeWell(juce::Rectangle<float> page, juce::Rectangle<float> tabArea)
{
    constexpr float r = 4.0f, fillet = 10.0f;
    const float top = tabArea.getY(), edge = page.getY();
    const bool flushLeft = tabArea.getX() - page.getX() < fillet + r, flushRight = page.getRight() - tabArea.getRight() < fillet + r;
    const float a = flushLeft ? page.getX() : tabArea.getX(), b = flushRight ? page.getRight() : tabArea.getRight();

    juce::Path outline;
    if (flushLeft)
        outline.startNewSubPath(a, edge);
    else
    {
        outline.startNewSubPath(a - fillet, edge);
        turnTo(outline, { a, edge }, { a, edge - fillet });
    }
    outline.lineTo(a, top + r);
    turnTo(outline, { a, top }, { a + r, top });
    outline.lineTo(b - r, top);
    turnTo(outline, { b, top }, { b, top + r });
    if (flushRight)
        outline.lineTo(b, edge);
    else
    {
        outline.lineTo(b, edge - fillet);
        turnTo(outline, { b, edge }, { b + fillet, edge });
    }
    if (!flushRight)
    {
        outline.lineTo(page.getRight() - r, edge);
        turnTo(outline, page.getTopRight(), { page.getRight(), edge + r });
    }
    outline.lineTo(page.getRight(), page.getBottom() - r);
    turnTo(outline, page.getBottomRight(), { page.getRight() - r, page.getBottom() });
    outline.lineTo(page.getX() + r, page.getBottom());
    turnTo(outline, page.getBottomLeft(), { page.getX(), page.getBottom() - r });
    if (!flushLeft)
    {
        outline.lineTo(page.getX(), edge + r);
        turnTo(outline, page.getTopLeft(), { page.getX() + r, edge });
    }
    outline.closeSubPath();
    return outline;
}
} // namespace

// ---- Footer ----------------------------------------------------------------------------------------------------
Footer::Footer(UiModel& m, FooterReadouts r) : model(m), readouts(std::move(r))
{
    setTitle("Status");
    setInterceptsMouseClicks(false, false);
    refresh();
}

juce::String Footer::formatCpu(float load)
{
    return "CPU " + juce::String(100.0f * juce::jmax(0.0f, load), 1) + " %";
}

juce::String Footer::formatLatency(float ms)
{
    return "Latency " + juce::String(juce::jmax(0.0f, ms), 1) + " ms";
}

juce::String Footer::formatRate(double hostRate, int blockSize)
{
    if (hostRate <= 0.0)
        return "Rate --";
    const auto dot = juce::String::fromUTF8(" \xc2\xb7 ");
    return "Rate " + juce::String(hostRate / 1000.0, hostRate == std::round(hostRate / 1000.0) * 1000.0 ? 0 : 1) + " kHz"
           + (blockSize > 0 ? dot + juce::String(blockSize) : juce::String());
}

void Footer::refresh()
{
    const auto texts = std::make_tuple(formatCpu(readouts.cpuLoad ? readouts.cpuLoad() : 0.0f),
                                       formatLatency(readouts.latencyMs ? readouts.latencyMs() : 0.0f),
                                       formatRate(model.getHostSampleRate(), model.getHostBlockSize()),
                                       "Engine " + juce::String(engine::Engine::engineRate / 1000.0, 0) + " kHz");
    if (std::tie(cpuText, latencyText, rateText, engineText) == texts)
        return;
    std::tie(cpuText, latencyText, rateText, engineText) = texts;
    setDescription(getText());
    repaint();
}

juce::String Footer::getText() const
{
    return cpuText + " | " + latencyText + " | " + rateText + " | " + engineText;
}

void Footer::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().reduced(4, 0);
    g.setFont(juce::FontOptions(12.0f));
    g.setColour(tokenColour(*this, Token::ink));
    for (const auto* text : { &cpuText, &latencyText, &rateText, &engineText })
    {
        g.drawText(*text, area.removeFromLeft(140), juce::Justification::centredLeft, false);
    }
    g.setColour(tokenColour(*this, Token::inkMuted));
#ifdef UMBRIEL_EDITOR_VERSION
    const juce::String version = "Umbriel Bass " UMBRIEL_EDITOR_VERSION;
#else
    const juce::String version = "Umbriel Bass";
#endif
    g.drawText(version, area.removeFromRight(150), juce::Justification::centredRight, false);
    g.drawText("Captures from TONE3000", area.removeFromRight(170), juce::Justification::centredRight, false);
    g.drawText("Click a station or chip to open its page", area, juce::Justification::centred, true);
}

// ---- MainPanel -----------------------------------------------------------------------------------------------
MainPanel::MainPanel(UiModel& m) : model(m)
{
    setTitle("Main panel");
    // Tab order follows the signal: the window, the chain row (stations and chips in order), then the open page.
    hero.setExplicitFocusOrder(1);
    chainRow.setExplicitFocusOrder(2);
    pages.setExplicitFocusOrder(3);
    addAndMakeVisible(hero);
    addAndMakeVisible(chainRow);
    addAndMakeVisible(pages);
    addAndMakeVisible(footer);

    chainRow.onStationSelected = [this](Station station) { pages.select(station); };
    pages.onSelected = [this](Station station)
    {
        chainRow.setSelected(station);
        repaint();
    };
    chainRow.setSelected(pages.getSelected());

    // N13: grabbing Phase rotate or Fine delay (mouse or keys) while it's Auto first sets its parameter to the auto value
    // and turns it Manual, before the knob takes the value its gesture starts from, so nothing jumps.
    for (const auto& [id, control] : { std::pair { ids::alignRotate, UmbrielProcessor::AlignControl::rotate },
                                       std::pair { ids::alignDelay, UmbrielProcessor::AlignControl::delay } })
        if (auto* bound = findControl(id); bound != nullptr && bound->isBound() && !bound->onKnobPress)
            bound->onKnobPress = [this, bound, which = control]
            {
                model.touchAlignControl(which);
                const auto* parameter = bound->getParameter();
                bound->getSlider().setValue(parameter->convertFrom0to1(parameter->getValue()), juce::dontSendNotification);
            };

    setSize(preferredWidth, preferredHeight);
    refresh(true);
}

MainPanel::~MainPanel() = default;

void MainPanel::runSlotAction(UiModel& model, UiModel::Slot slot)
{
    const auto state = model.getSlotInfo(slot).state;
    if (state == UiModel::SlotState::changed)
    {
        if (const auto error = model.useChangedFile(slot); error.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Couldn't use the file", error);
    }
    else if (state == UiModel::SlotState::missing || state == UiModel::SlotState::failed)
    {
        model.reconnect(slot);
    }
}

void MainPanel::runSlotAction(UiModel::Slot slot)
{
    runSlotAction(model, slot);
    refresh(true);
}

std::vector<BoundControl*> MainPanel::getControls() const
{
    std::vector<BoundControl*> result;
    collectBoundControls(hero, result);
    for (auto s : allStations)
        collectBoundControls(const_cast<PageHost&>(pages).getPage(s), result);
    return result;
}

BoundControl* MainPanel::findControl(const juce::String& id) const
{
    for (auto* control : getControls())
        if (control->getParameterId() == id)
            return control;
    return nullptr;
}

juce::Component* MainPanel::findPageComponent(const juce::String& componentId) const
{
    for (auto s : allStations)
        if (auto* found = findById(const_cast<PageHost&>(pages).getPage(s), componentId))
            return found;
    return nullptr;
}

SlotView& MainPanel::getSlotView(UiModel::Slot slot) noexcept
{
    auto* view = dynamic_cast<SlotView*>(findPageComponent(slot == UiModel::Slot::model ? captureSlotId : cabSlotId));
    return view != nullptr ? *view : missingSlot;
}

juce::Button& MainPanel::getPhonePreviewToggle() noexcept
{
    auto* button = dynamic_cast<juce::Button*>(findPageComponent(phonePreviewId));
    return button != nullptr ? *button : missingToggle;
}

const juce::Label& MainPanel::getPhoneWarning() noexcept
{
    auto* label = dynamic_cast<juce::Label*>(findPageComponent(phoneWarningId));
    return label != nullptr ? *label : missingLabel;
}

// N13: while Phase rotate or Fine delay is Auto, its knob shows the auto value (display only: the parameter keeps its own
// value until the knob is grabbed, which seeds it).
void MainPanel::showAutoAlignValues()
{
    const auto values = model.getAutoAlignValues();
    for (const auto& [id, autoId, shown] : { std::tuple { ids::alignRotate, ids::alignRotateAuto, values.rotateDeg },
                                             std::tuple { ids::alignDelay, ids::alignDelayAuto, values.delayMs } })
    {
        auto* bound = findControl(id);
        const auto* autoFlag = model.findParameter(autoId);
        if (bound == nullptr || !bound->isBound() || autoFlag == nullptr || autoFlag->getValue() < 0.5f
            || bound->getSlider().isMouseButtonDown())
            continue;
        bound->getSlider().setValue(shown, juce::dontSendNotification);
    }
}

void MainPanel::refresh(bool slow)
{
    chainRow.refresh(slow);
    hero.refresh(slow); // N19: tuner, Split line and band handles, Listen; sum health on slow ticks
    if (auto* page = dynamic_cast<RefreshablePage*>(&pages.getVisiblePage()))
        page->refreshPage(slow);
    if (!slow)
        return;
    footer.refresh();
    showAutoAlignValues();
    // The slot cards on the Amp + Cab page (wherever the page put them).
    for (auto slot : { UiModel::Slot::model, UiModel::Slot::ir })
    {
        auto& view = getSlotView(slot);
        if (&view != &missingSlot)
            view.update(model.getSlotInfo(slot));
    }
}

void MainPanel::paint(juce::Graphics& g)
{
    // The page well and the selected station's tab are one shape with one outline, drawn here under the chain row
    // and the page: the page's top edge turns up into the tab and comes back down, so nothing has to line up.
    const auto tabArea = (chainRow.getTabBounds(pages.getSelected()) + chainRow.getPosition()).toFloat();
    const auto well = makeWell(pages.getBounds().toFloat().reduced(0.5f), tabArea.reduced(0.5f, 0.0f).translated(0.0f, 0.5f));
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillPath(well);
    const juce::PathStrokeType line(1.0f);
    g.setColour(tokenColour(*this, Token::outline));
    g.strokePath(well, line);
    // The accent runs around the tab and on along the page's own edge, fading with distance from the tab, so the
    // page reads as the tab's and the far corners stay quiet.
    const auto accent = tokenColour(*this, Token::accent);
    const juce::Point<float> foot(tabArea.getCentreX(), (float) pages.getY());
    const float solid = foot.getDistanceFrom(tabArea.getTopLeft()) + 4.0f, reach = solid + accentFade;
    juce::ColourGradient glow(accent.withAlpha(0.6f), foot.x, foot.y, accent.withAlpha(0.0f), foot.x + reach, foot.y, true);
    glow.addColour(solid / reach, accent.withAlpha(0.6f));
    g.setGradientFill(glow);
    g.strokePath(well, line);
    g.setColour(tokenColour(*this, Token::outline));
    g.fillRect(footer.getBounds().withHeight(1).translated(0, -2));
}

void MainPanel::resized()
{
    auto area = getLocalBounds();
    hero.setBounds(area.removeFromTop(windowHeight).reduced(margin, 0).withTrimmedTop(2));
    area.removeFromTop(gap);
    footer.setBounds(area.removeFromBottom(footerHeight).reduced(margin - 4, 0));
    chainRow.setBounds(area.removeFromTop(ChainRow::preferredHeight));
    // F3: N3's page well, 1408 x 390 at (16, 478) of the 1440 x 900 editor: the size every page is laid out for.
    pages.setBounds(area.reduced(margin - 4, 0).withTrimmedTop(2).withTrimmedBottom(2));
}
} // namespace umbriel::ui
