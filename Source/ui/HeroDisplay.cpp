// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "HeroDisplay.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;
using ListenMode = UiModel::ListenMode;
constexpr float bandTopDb = 12.0f;
constexpr int splitHandleWidth = 14, pillWidth = 84, pillHeight = 18;

const juce::String& predictionNote()
{
    static const juce::String note { "This is the phase fit's prediction, measured on the capture when it loaded "
                                     "(not a live measurement)." };
    return note;
}
} // namespace

// ---- Sum health ----------------------------------------------------------------------------------------------
std::optional<double> predictedNotchDb(const engine::autoalign::Table& table, double splitHz, bool lr4)
{
    const auto& grid = table.gridHz;
    if (!table.valid || !(grid.front() > 0.0) || !(grid.back() > grid.front()))
        return std::nullopt;
    const size_t s = lr4 ? 1 : 0;
    const double f = std::clamp(std::isfinite(splitHz) ? splitHz : 150.0, grid.front(), grid.back());
    size_t i = 0;
    while (i + 2 < (size_t) engine::autoalign::gridSize && f > grid[i + 1])
        ++i;
    const double span = std::log(grid[i + 1] / grid[i]);
    const double x = span > 0.0 ? std::clamp(std::log(f / grid[i]) / span, 0.0, 1.0) : 0.0;
    const double a = table.splitNotchDb[2 * i + s], b = table.splitNotchDb[2 * (i + 1) + s];
    if (std::isfinite(a) && std::isfinite(b))
        return a + x * (b - a);
    const double nearer = x < 0.5 ? a : b;
    if (std::isfinite(nearer))
        return nearer;
    return std::nullopt;
}

Token alignChipToken(UmbrielProcessor::AlignChip chip) noexcept
{
    using Chip = UmbrielProcessor::AlignChip;
    return chip == Chip::locked ? Token::accentStrong
           : chip == Chip::ok   ? Token::accent
           : chip == Chip::check ? Token::warning
                                 : Token::inkMuted;
}

SumHealth sumHealth(const engine::autoalign::Table& table, const UmbrielProcessor::AlignChipInfo& chip, double splitHz,
                    bool lr4, int mode)
{
    using Chip = UmbrielProcessor::AlignChip;
    using State = SumHealth::State;
    SumHealth h;
    h.colour = alignChipToken(chip.chip);
    if (mode == pid::modeAmp || mode == pid::modeDi)
    {
        h.state = State::noSum;
        h.colour = Token::inkMuted;
        h.text = mode == pid::modeAmp ? "no band sum in Amp" : "no band sum in DI";
        h.tooltip = "Sum health shows where the clean and amp bands add: Split and Blend modes.";
        return h;
    }
    switch (chip.chip)
    {
        case Chip::off:
            h.text = "not measured";
            h.tooltip = "Sum health: load a capture. Phase alignment measures it and predicts how the bands add.";
            return h;
        case Chip::measuring:
            h.state = State::measuring;
            h.text = juce::String::fromUTF8("measuring\xe2\x80\xa6");
            h.tooltip = "Measuring the capture's phase. The prediction appears when the fit lands.";
            return h;
        case Chip::manual:
            h.state = State::manual;
            h.text = "manual phase";
            h.tooltip = "A Phase control is manual, so the fit's prediction doesn't describe what plays. Re-align "
                        "returns Polarity, Phase rotate and Fine delay to Auto.";
            return h;
        case Chip::locked:
        case Chip::ok:
        case Chip::check:
            break;
    }
    if (!table.valid || !table.measured)
    {
        h.text = "not measured";
        h.tooltip = "No measured fit for this capture (the fit failed, so a fallback plays). " + chip.detail;
        return h;
    }
    const bool blend = mode == pid::modeBlend;
    std::optional<double> notch;
    if (blend)
    {
        if (std::isfinite(table.blendNotchDb))
            notch = table.blendNotchDb;
    }
    else
    {
        notch = predictedNotchDb(table, splitHz, lr4);
    }
    const auto where = blend ? juce::String("In Blend")
                             : "At " + juce::String(juce::roundToInt(splitHz)) + " Hz (" + (lr4 ? "LR4" : "LR2") + ")";
    if (!notch.has_value())
    {
        h.state = State::notPredicted;
        h.text = "no prediction";
        h.tooltip = where + " the fit made no prediction. " + predictionNote();
        return h;
    }
    h.state = State::predicted;
    h.notchDb = juce::jmax(0.0, *notch);
    h.text = h.notchDb < sumFlatDb ? juce::String("sum within 0.1 dB") : "notch " + juce::String(h.notchDb, 1) + " dB";
    h.tooltip = where + ", the deepest dip where the bands cross is predicted at " + juce::String(h.notchDb, 1)
                + " dB. " + predictionNote();
    return h;
}

// ---- ListenLatch ---------------------------------------------------------------------------------------------
ListenLatch::Mode ListenLatch::press(Mode current, Mode button) noexcept
{
    pressedWhileOn = current == button;
    return button;
}

ListenLatch::Mode ListenLatch::release(Mode current, Mode button, double heldMs) noexcept
{
    if (current != button)
        return current; // something else changed it meanwhile
    const bool second = pressedWhileOn;
    pressedWhileOn = false;
    return (heldMs >= holdMs || second) ? Mode::off : button;
}

// ---- ParameterHandle -----------------------------------------------------------------------------------------
// A ranged value whose text carries its unit ("150 Hz", "-inf"), which JUCE's ranged-numeric interface doesn't allow.
class ParameterHandle::ValueInterface : public juce::AccessibilityValueInterface
{
public:
    explicit ValueInterface(ParameterHandle& h) : handle(h) {}
    bool isReadOnly() const override { return !handle.isBound(); }
    double getCurrentValue() const override { return handle.getValue(); }
    void setValue(double value) override { handle.setFromUser((float) value); }
    juce::String getCurrentValueAsString() const override { return handle.getValueText(); }
    void setValueAsString(const juce::String& text) override
    {
        setValue(text.retainCharacters("-+0123456789.").getDoubleValue());
    }
    AccessibleValueRange getRange() const override
    {
        if (handle.parameter == nullptr)
            return {};
        const auto& range = handle.parameter->getNormalisableRange();
        return { { range.start, range.end }, range.interval > 0.0f ? (double) range.interval : 0.0 };
    }

private:
    ParameterHandle& handle;
};

ParameterHandle::ParameterHandle(UiModel& m, const juce::String& id, const juce::String& name, Style s)
    : model(m), parameterId(id), style(s)
{
    setTitle(name);
    setWantsKeyboardFocus(true);
    setMouseCursor(style == Style::line ? juce::MouseCursor::LeftRightResizeCursor
                                        : juce::MouseCursor::UpDownResizeCursor);
    parameter = model.findParameter(id);
    if (parameter != nullptr)
    {
        attachment = std::make_unique<juce::ParameterAttachment>(*parameter, [this](float value) { valueChanged(value); });
        attachment->sendInitialUpdate();
    }
    else
    {
        // Absent (an older build or a test lookup): a disabled placeholder at the registry default.
        if (const auto* spec = umbriel::params::find(id))
            current = spec->defaultValue;
        setEnabled(false);
    }
}

ParameterHandle::~ParameterHandle()
{
    if (dragging && attachment != nullptr)
        attachment->endGesture();
}

float ParameterHandle::getValue() const
{
    return current;
}

juce::String ParameterHandle::getValueText() const
{
    return format ? format(current) : juce::String(current, 1);
}

void ParameterHandle::valueChanged(float physical)
{
    if (physical == current)
        return;
    current = physical;
    repaint();
    if (auto* handler = getAccessibilityHandler())
        handler->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
    if (onValueChanged)
        onValueChanged();
}

void ParameterHandle::setFromUser(float physical)
{
    if (attachment == nullptr)
        return;
    const auto& range = parameter->getNormalisableRange();
    attachment->setValueAsCompleteGesture(juce::jlimit(range.start, range.end, physical));
}

void ParameterHandle::mouseDown(const juce::MouseEvent& e)
{
    if (attachment == nullptr || reference == nullptr || !valueAt || !positionOf || dragging)
        return;
    dragging = true;
    resetInDrag = false;
    dragStartValue = current;
    dragStartPosition = positionOf(current);
    grabPosition = e.getEventRelativeTo(reference).position;
    attachment->beginGesture();
    // A double-click's second press carries the reset in its own gesture: JUCE calls mouseDoubleClick only after
    // that press's mouseUp, by which time a wobble would already have moved the value.
    if (e.getNumberOfClicks() >= 2)
        resetToDefault();
    repaint();
}

void ParameterHandle::mouseDrag(const juce::MouseEvent& e)
{
    if (!dragging || resetInDrag)
        return;
    // Relative to the grab, so a click without movement changes nothing; Shift for fine control.
    auto delta = e.getEventRelativeTo(reference).position - grabPosition;
    if (e.mods.isShiftDown())
        delta *= 0.1f;
    attachment->setValueAsPartOfGesture(valueAt(dragStartPosition + delta));
}

void ParameterHandle::mouseUp(const juce::MouseEvent&)
{
    if (!dragging)
        return;
    dragging = false;
    attachment->endGesture();
    repaint();
}

void ParameterHandle::mouseDoubleClick(const juce::MouseEvent&)
{
    // Normally the second press already reset (and this is a no-op: the attachment skips an unchanged value).
    resetToDefault();
}

void ParameterHandle::resetToDefault()
{
    if (attachment == nullptr)
        return;
    const float defaultValue = parameter->convertFrom0to1(parameter->getDefaultValue());
    if (dragging) // inside a press's gesture: no nested gesture
    {
        attachment->setValueAsPartOfGesture(defaultValue);
        resetInDrag = true;
    }
    else
    {
        attachment->setValueAsCompleteGesture(defaultValue);
    }
}

bool ParameterHandle::keyPressed(const juce::KeyPress& key)
{
    if (attachment == nullptr || !step)
        return false;
    const int code = key.getKeyCode();
    const bool fine = key.getModifiers().isShiftDown();
    const auto& range = parameter->getNormalisableRange();
    if (code == juce::KeyPress::homeKey || code == juce::KeyPress::endKey)
    {
        setFromUser(code == juce::KeyPress::homeKey ? range.start : range.end);
        return true;
    }
    int direction = 0;
    bool page = false;
    if (code == juce::KeyPress::upKey || code == juce::KeyPress::rightKey)
        direction = 1;
    else if (code == juce::KeyPress::downKey || code == juce::KeyPress::leftKey)
        direction = -1;
    else if (code == juce::KeyPress::pageUpKey || code == juce::KeyPress::pageDownKey)
    {
        direction = code == juce::KeyPress::pageUpKey ? 1 : -1;
        page = true;
    }
    if (direction == 0)
        return false;
    setFromUser(step(current, direction, fine, page));
    return true;
}

void ParameterHandle::paint(juce::Graphics& g)
{
    const auto* theme = themeOf(*this);
    const bool focused = theme != nullptr ? theme->showsFocusRing(*this) : hasKeyboardFocus(true);
    const auto active = tokenColour(*this, dragging || focused ? Token::accentStrong : Token::ink);
    if (style == Style::line)
    {
        auto tab = getLocalBounds().toFloat().removeFromTop(18.0f).reduced(1.0f, 0.0f);
        g.setColour(isEnabled() ? active : active.withAlpha(0.4f));
        g.fillRoundedRectangle(tab, 3.0f);
        g.setColour(tokenColour(*this, Token::surfaceSunken));
        for (int i = -1; i <= 1; ++i)
            g.fillRect(tab.getCentreX() - 3.0f, tab.getCentreY() + 3.0f * (float) i - 0.5f, 6.0f, 1.0f);
        if (focused && theme != nullptr)
            theme->drawFocusRing(g, tab.expanded(1.0f), 3.0f);
        return;
    }
    auto pill = getLocalBounds().toFloat().reduced(1.0f);
    g.setColour(tokenColour(*this, token).withAlpha(isEnabled() ? 0.95f : 0.4f));
    g.fillRoundedRectangle(pill, pill.getHeight() * 0.5f);
    if (dragging || focused)
    {
        g.setColour(active);
        g.drawRoundedRectangle(pill, pill.getHeight() * 0.5f, 1.5f);
    }
    g.setColour(tokenColour(*this, Token::surfaceSunken));
    g.setFont(juce::FontOptions(11.0f).withStyle("Bold"));
    g.drawText(caption + " " + getValueText(), getLocalBounds(), juce::Justification::centred, false);
    if (focused && theme != nullptr)
        theme->drawFocusRing(g, pill.expanded(1.0f), pill.getHeight() * 0.5f);
}

std::unique_ptr<juce::AccessibilityHandler> ParameterHandle::createAccessibilityHandler()
{
    std::unique_ptr<juce::AccessibilityValueInterface> value = std::make_unique<ValueInterface>(*this);
    return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::slider,
                                                        juce::AccessibilityActions {},
                                                        juce::AccessibilityHandler::Interfaces { std::move(value) });
}

// ---- ListenButton --------------------------------------------------------------------------------------------
ListenButton::ListenButton(HeroDisplay& o, UiModel::ListenMode m, const juce::String& text)
    : juce::TextButton(text), owner(o), mode(m)
{
    setTitle(text);
    // Clicks don't toggle (the latch decides), but the button is toggleable so screen readers hear it as a checkable
    // button whose checked state is the active listen mode (HeroDisplay::syncListenButtons sets it).
    setClickingTogglesState(false);
    setToggleable(true);
}

void ListenButton::mouseDown(const juce::MouseEvent& e)
{
    mouseDriven = true;
    juce::TextButton::mouseDown(e);
    if (isEnabled())
        owner.listenPressed(mode);
}

void ListenButton::mouseUp(const juce::MouseEvent& e)
{
    juce::TextButton::mouseUp(e);
    if (!mouseDriven)
        return;
    mouseDriven = false;
    if (isEnabled())
        owner.listenReleased(mode, (double) e.getLengthOfMousePress());
}

void ListenButton::clicked()
{
    if (!mouseDriven)
        owner.listenToggled(mode);
}

// ---- HeroDisplay ---------------------------------------------------------------------------------------------
float HeroDisplay::bandDbAt(float y, float plotHeight) noexcept
{
    const float t = plotHeight > 0.0f ? juce::jlimit(0.0f, 1.0f, y / plotHeight) : 1.0f;
    const float bottom = pid::bandLevelMinusInfinity - 0.05f; // the parameter's minimum (-37): -inf
    return bandTopDb - t * (bandTopDb - bottom);
}

float HeroDisplay::bandYAt(float db, float plotHeight) noexcept
{
    const float bottom = pid::bandLevelMinusInfinity - 0.05f;
    return (bandTopDb - juce::jlimit(bottom, bandTopDb, db)) / (bandTopDb - bottom) * plotHeight;
}

juce::String HeroDisplay::formatBandDb(float db)
{
    if (db <= pid::bandLevelMinusInfinity)
        return "-inf";
    return (db > 0.05f ? "+" : "") + juce::String(db, 1) + " dB";
}

HeroDisplay::HeroDisplay(UiModel& m)
    : model(m), sonar(m), splitHandle(m, ids::splitFreq, "Split", ParameterHandle::Style::line),
      cleanHandle(m, ids::cleanLevel, "Clean level", ParameterHandle::Style::pill),
      ampHandle(m, ids::ampLevel, "Amp level", ParameterHandle::Style::pill),
      soloClean(*this, ListenMode::soloClean, "Solo Clean"), soloAmp(*this, ListenMode::soloAmp, "Solo Amp"),
      xray(*this, ListenMode::xray, "X-ray")
{
    setTitle("Hero display");
    setDescription("Sonar low-end display: Split line, band levels, open-string ticks, sum health, Listen and tuner");
    addAndMakeVisible(sonar);

    splitHandle.reference = &sonar;
    splitHandle.valueAt = [this](juce::Point<float> p)
    { return juce::jlimit(splitMinHz, splitMaxHz, (float) getAxis().hzAt(p.x)); };
    splitHandle.positionOf = [this](float hz) { return juce::Point<float>(getAxis().xAt(hz), 0.0f); };
    // Arrows: a semitone; Shift: 1 Hz; Page: half an octave.
    splitHandle.step = [](float hz, int direction, bool fine, bool page)
    {
        if (fine)
            return hz + (float) direction;
        return hz * std::pow(2.0f, (float) direction * (page ? 0.5f : 1.0f / 12.0f));
    };
    splitHandle.format = [](float hz) { return juce::String(juce::roundToInt(hz)) + " Hz"; };
    splitHandle.setDescription("Split frequency: the clean band plays below it, the amp band above");
    splitHandle.setTooltip("Drag to set Split (Shift: fine; double-click: 150 Hz). Open-string fundamentals left of "
                           "the line stay clean.");

    for (auto* handle : { &cleanHandle, &ampHandle })
    {
        handle->reference = &sonar;
        handle->valueAt = [this](juce::Point<float> p) { return bandDbAt(p.y, (float) sonar.getHeight()); };
        handle->positionOf = [this](float db) { return juce::Point<float>(0.0f, bandYAt(db, (float) sonar.getHeight())); };
        // Arrows: 0.5 dB; Shift: 0.1 dB; Page: 6 dB; up from -inf starts at -36 dB.
        handle->step = [](float db, int direction, bool fine, bool page)
        {
            if (db <= pid::bandLevelMinusInfinity && direction > 0)
                return -36.0f;
            return db + (float) direction * (fine ? 0.1f : page ? 6.0f : 0.5f);
        };
        handle->format = [](float db) { return formatBandDb(db); };
    }
    cleanHandle.caption = "Clean";
    cleanHandle.token = Token::bandClean;
    cleanHandle.setDescription("Clean band level, -inf at the bottom");
    cleanHandle.setTooltip("Drag up or down: Clean level (bottom: -inf; double-click: 0 dB)");
    ampHandle.caption = "Amp";
    ampHandle.token = Token::bandAmp;
    ampHandle.setDescription("Amp band level, -inf at the bottom");
    ampHandle.setTooltip("Drag up or down: Amp level (bottom: -inf; double-click: 0 dB)");

    for (auto* handle : { &splitHandle, &cleanHandle, &ampHandle })
    {
        handle->onValueChanged = [this] { updateFromParameters(); };
        addAndMakeVisible(*handle);
    }

    soloClean.setTooltip("Solo Clean: hear only the clean band (the DI with no capture or in DI mode). Click to latch, "
                         "click again to stop; hold to listen while held.");
    soloAmp.setTooltip("Solo Amp: hear only the amp band. Click to latch, click again to stop; hold to listen while held.");
    xray.setTooltip("X-ray: hear only the crossover region, where the bands meet. Click to latch, click again to stop; "
                    "hold to listen while held.");
    for (auto* button : { &soloClean, &soloAmp, &xray })
        addAndMakeVisible(*button);

    sumCaption.setText("SUM", juce::dontSendNotification);
    sumCaption.setFont(juce::FontOptions(11.0f));
    sumCaption.setInterceptsMouseClicks(false, false);
    sumLabel.setTitle("Sum health");
    sumLabel.setFont(juce::FontOptions(14.0f).withStyle("Bold"));
    addAndMakeVisible(sumCaption);
    addAndMakeVisible(sumLabel);
    showSumHealth({}, {});
    haveHealthInputs = false;

    updateFromParameters();
    syncListenButtons();
}

HeroDisplay::~HeroDisplay()
{
    if (model.getListenMode() != ListenMode::off)
        model.setListenMode(ListenMode::off);
}

ListenButton& HeroDisplay::getListenButton(UiModel::ListenMode mode) noexcept
{
    return mode == ListenMode::soloClean ? soloClean : mode == ListenMode::soloAmp ? soloAmp : xray;
}

void HeroDisplay::listenPressed(UiModel::ListenMode button)
{
    model.setListenMode(latch.press(model.getListenMode(), button));
    syncListenButtons();
}

void HeroDisplay::listenReleased(UiModel::ListenMode button, double heldMs)
{
    model.setListenMode(latch.release(model.getListenMode(), button, heldMs));
    syncListenButtons();
}

void HeroDisplay::listenToggled(UiModel::ListenMode button)
{
    model.setListenMode(ListenLatch::toggle(model.getListenMode(), button));
    syncListenButtons();
}

void HeroDisplay::syncListenButtons()
{
    const auto current = model.getListenMode();
    for (auto* button : { &soloClean, &soloAmp, &xray })
        button->setToggleState(button->getMode() == current, juce::dontSendNotification);
}

void HeroDisplay::setTuner(const umbriel::analysis::TunerReading& reading)
{
    juce::String text = "--", detail;
    int lit = -1;
    if (reading.hasNote)
    {
        text = juce::String(reading.noteName) + juce::String(reading.octave);
        detail = (reading.cents >= 0.0 ? "+" : "") + juce::String(reading.cents, 1) + " c   " + juce::String(reading.hz, 2)
                 + " Hz";
        for (int i = 0; i < (int) openStrings.size(); ++i)
            if (std::strcmp(reading.noteName, openStrings[(size_t) i].name) == 0 && reading.octave == openStrings[(size_t) i].octave)
                lit = i;
    }
    if (lit != litString)
    {
        litString = lit;
        updateFromParameters();
        repaint(axisArea);
    }
    if (text == tunerText && detail == tunerDetail)
        return;
    tunerText = text;
    tunerDetail = detail;
    repaint(readoutArea);
}

void HeroDisplay::refresh(bool slow)
{
    setTuner(model.getReadings().tuner);
    updateFromParameters(); // mode and Blend have no handle here; the rest is cheap when nothing changed
    syncListenButtons();
    sonar.updateRunning();
    if (slow)
        showSumHealth(model.getAlignTable(), model.getPhaseChip());
}

void HeroDisplay::showSumHealth(const engine::autoalign::Table& table, const UmbrielProcessor::AlignChipInfo& chip)
{
    lastTable = table;
    lastChip = chip;
    haveHealthInputs = true;
    const float split = model.getValue(ids::splitFreq);
    const bool lr4 = juce::roundToInt(model.getValue(ids::splitSlope)) == 1;
    const int mode = juce::roundToInt(model.getValue(ids::mode));
    health = sumHealth(table, chip, split, lr4, mode);
    const auto colour = tokenColour(*this, health.colour);
    if (sumLabel.getText() != health.text)
        sumLabel.setText(health.text, juce::dontSendNotification);
    if (sumLabel.getTooltip() != health.tooltip)
        sumLabel.setTooltip(health.tooltip);
    sumLabel.setColour(juce::Label::textColourId, colour);
    sumLabel.setDescription(health.tooltip);

    // The curve along the Split axis: the prediction at every Split the grid covers, in Split mode only.
    using State = SumHealth::State;
    const bool curve = mode == pid::modeSplit && (health.state == State::predicted || health.state == State::notPredicted);
    if (!curve || sonar.getWidth() <= 0)
    {
        sonar.clearHealthCurve();
        return;
    }
    const auto axis = getAxis();
    healthCurve.resize((size_t) sonar.getWidth()); // allocates only when the width changes
    const double lowest = juce::jmax((double) splitMinHz, table.gridHz.front());
    const double highest = juce::jmin((double) splitMaxHz, table.gridHz.back());
    for (size_t x = 0; x < healthCurve.size(); ++x)
    {
        const double hz = axis.hzAt((float) x + 0.5f);
        float value = std::numeric_limits<float>::quiet_NaN();
        if (hz >= lowest && hz <= highest)
            if (const auto notch = predictedNotchDb(table, hz, lr4))
                value = (float) juce::jmax(0.0, *notch);
        healthCurve[x] = value;
    }
    sonar.setHealthCurve(healthCurve, colour);
}

void HeroDisplay::updateFromParameters()
{
    const int mode = juce::roundToInt(model.getValue(ids::mode));
    const float split = splitHandle.getValue();
    const float blend = juce::jlimit(0.0f, 1.0f, model.getValue(ids::blend) / 100.0f);
    const auto axis = getAxis();
    const float plotHeight = (float) sonar.getHeight();

    SonarView::Overlay overlay;
    overlay.splitActive = mode == pid::modeSplit;
    overlay.splitX = sonar.getWidth() > 0 ? juce::roundToInt(axis.xAt(split)) : -1;
    if (sonar.getHeight() > 0)
    {
        if (cleanHandle.getValue() > pid::bandLevelMinusInfinity)
            overlay.cleanLevelY = juce::roundToInt(bandYAt(cleanHandle.getValue(), plotHeight));
        if (ampHandle.getValue() > pid::bandLevelMinusInfinity)
            overlay.ampLevelY = juce::roundToInt(bandYAt(ampHandle.getValue(), plotHeight));
    }
    overlay.ampBelow = mode == pid::modeSplit ? 0.0f : mode == pid::modeBlend ? blend : mode == pid::modeAmp ? 1.0f : 0.0f;
    overlay.ampAbove = mode == pid::modeSplit ? 1.0f : mode == pid::modeBlend ? blend : mode == pid::modeAmp ? 1.0f : 0.0f;
    if (sonar.getWidth() > 0)
        for (size_t i = 0; i < openStrings.size(); ++i)
            overlay.stringX[i] = juce::roundToInt(axis.xAt(openStrings[i].hz));
    overlay.litString = litString;
    sonar.setOverlay(overlay);

    const auto dot = juce::String::fromUTF8(" \xc2\xb7 ");
    juce::String text;
    if (mode == pid::modeSplit)
        text = "Clean below " + juce::String(juce::roundToInt(split)) + " Hz" + dot + "Amp above";
    else if (mode == pid::modeBlend)
        text = "Blend: clean and amp full range" + dot + juce::String(juce::roundToInt(blend * 100.0f)) + " % amp";
    else if (mode == pid::modeAmp)
        text = "Amp: everything through the capture";
    else
        text = "DI: clean only";
    if (text != contextText)
    {
        contextText = text;
        repaint(headerArea);
    }
    layoutHandles();
}

void HeroDisplay::layoutHandles()
{
    const auto plot = sonar.getBounds();
    if (plot.isEmpty())
        return;
    const auto& overlay = sonar.getOverlay();
    const int splitX = juce::jlimit(0, plot.getWidth(), overlay.splitX);
    splitHandle.setBounds(plot.getX() + splitX - splitHandleWidth / 2, plot.getY(), splitHandleWidth, plot.getHeight());

    // Each pill sits over its band at its level's height (the band's side of the line, or a half each when the line
    // doesn't divide), kept inside the plot.
    const bool divided = overlay.splitActive;
    const int cleanCentre = divided ? splitX / 2 : plot.getWidth() / 4;
    const int ampCentre = divided ? (splitX + plot.getWidth()) / 2 : plot.getWidth() * 3 / 4;
    const auto place = [&](ParameterHandle& handle, int centreX)
    {
        const int x = juce::jlimit(0, juce::jmax(0, plot.getWidth() - pillWidth), centreX - pillWidth / 2);
        const int y = juce::jlimit(0, juce::jmax(0, plot.getHeight() - pillHeight),
                                   juce::roundToInt(bandYAt(handle.getValue(), (float) plot.getHeight())) - pillHeight / 2);
        handle.setBounds(plot.getX() + x, plot.getY() + y, pillWidth, pillHeight);
    };
    place(cleanHandle, cleanCentre);
    place(ampHandle, ampCentre);
}

void HeroDisplay::resized()
{
    auto inner = getLocalBounds().reduced(8);
    headerArea = inner.removeFromTop(24);
    for (auto* button : { &xray, &soloAmp, &soloClean })
    {
        button->setBounds(headerArea.removeFromRight(78));
        headerArea.removeFromRight(4);
    }
    inner.removeFromTop(4);
    readoutArea = inner.removeFromRight(132);
    inner.removeFromRight(8);
    axisArea = inner.removeFromBottom(16);
    sonar.setBounds(inner);

    auto sumArea = readoutArea.withTrimmedTop(readoutArea.getHeight() - 40);
    sumCaption.setBounds(sumArea.removeFromTop(16));
    sumLabel.setBounds(sumArea);

    updateFromParameters();
    if (haveHealthInputs)
        showSumHealth(lastTable, lastChip);
}

void HeroDisplay::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(tokenColour(*this, Token::surfaceSunken));
    g.fillRoundedRectangle(area, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(area, cornerRadius, 1.0f);

    const auto ink = tokenColour(*this, Token::ink), muted = tokenColour(*this, Token::inkMuted);
    g.setColour(muted);
    g.setFont(juce::FontOptions(13.0f));
    g.drawText(contextText, headerArea, juce::Justification::centredLeft, true);

    // Axis: open-string names under their ticks, a few frequencies for scale.
    const auto axis = getAxis();
    const int plotX = sonar.getX();
    g.setFont(juce::FontOptions(11.0f).withStyle("Bold"));
    for (int i = 0; i < (int) openStrings.size(); ++i)
    {
        const int x = plotX + juce::roundToInt(axis.xAt(openStrings[(size_t) i].hz));
        g.setColour(i == litString ? tokenColour(*this, Token::accentStrong) : ink);
        g.drawText(openStrings[(size_t) i].name, x - 8, axisArea.getY(), 16, axisArea.getHeight(),
                   juce::Justification::centred, false);
    }
    g.setColour(muted);
    g.setFont(juce::FontOptions(10.0f));
    for (const auto& [hz, label] : { std::pair { 200.0, "200" }, std::pair { 500.0, "500" }, std::pair { 1000.0, "1k" },
                                     std::pair { 2000.0, "2k Hz" } })
    {
        const int x = plotX + juce::roundToInt(axis.xAt(hz));
        const bool last = hz >= 2000.0;
        g.drawText(label, last ? x - 40 : x - 16, axisArea.getY(), last ? 40 : 32, axisArea.getHeight(),
                   last ? juce::Justification::centredRight : juce::Justification::centred, false);
    }

    // Tuner.
    auto readout = readoutArea;
    g.setColour(muted);
    g.setFont(juce::FontOptions(11.0f));
    g.drawText("TUNER", readout.removeFromTop(16), juce::Justification::centredLeft);
    g.setColour(ink);
    g.setFont(juce::FontOptions(28.0f).withStyle("Bold"));
    g.drawText(tunerText, readout.removeFromTop(36), juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(juce::FontOptions(12.0f));
    g.drawText(tunerDetail, readout.removeFromTop(18), juce::Justification::centredLeft);
}
} // namespace umbriel::ui
