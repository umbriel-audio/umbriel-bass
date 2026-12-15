// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ChainRow.h"

#include <cmath>

namespace umbriel::ui
{
namespace
{
namespace pid = umbriel::params;

// Each station's column at the base width (1440): x and width. The Pre tray holds Comp and Env filter, the Post tray
// Translate; the trays' captions sit under their chips. Input and Output end at the page well's sides (16 and 1424),
// so their tabs rise straight out of the page's corners.
struct Column
{
    int x, width;
};
constexpr std::array<Column, std::size(allStations)> columns { {
    { 16, 104 },   // input
    { 130, 100 },  // comp (Pre tray)
    { 234, 124 },  // envFilter (Pre tray)
    { 396, 120 },  // split
    { 520, 386 },  // ampCab
    { 910, 112 },  // eq
    { 1032, 128 }, // translate (Post tray)
    { 1262, 162 }, // output
} };
constexpr Column preTray { 124, 268 }, postTray { 1026, 232 };
constexpr int dividers[] { 121, 394, 518, 908, 1024, 1260 };
constexpr int grooveTop = 10, grooveHeight = 32, chipHeight = 44;
constexpr int tabTop = 5; // a selected station's tab rises a little above the groove

bool isChip(Station s) { return s == Station::comp || s == Station::envFilter || s == Station::translate; }

juce::String withSign(float db, int decimals = 1)
{
    return (db > 0.05f ? "+" : "") + juce::String(db, decimals) + " dB";
}
} // namespace

// ---- StationTab ----------------------------------------------------------------------------------------------------
StationTab::StationTab(Station s, bool isChipTab) : juce::TextButton(stationName(s)), station(s), chip(isChipTab)
{
    setClickingTogglesState(false);
    setToggleable(true); // screen readers hear the selected page as checked
    setWantsKeyboardFocus(true);
    style::setKeyKind(*this, chip ? style::KeyKind::chip : style::KeyKind::tab);
    setDescription("Opens the " + stationName(s) + " page");
    setTooltip("Opens the " + stationName(s) + " page");
}

bool StationTab::keyPressed(const juce::KeyPress& key)
{
    if (key.isKeyCode(juce::KeyPress::spaceKey) || key.isKeyCode(juce::KeyPress::returnKey))
    {
        if (isEnabled() && onClick)
            onClick();
        return true;
    }
    return juce::TextButton::keyPressed(key);
}

void StationTab::setValue(const juce::String& text)
{
    if (value == text)
        return;
    value = text;
    // The LookAndFeel draws a chip's second line from the text after the newline.
    setButtonText(stationName(station) + (text.isNotEmpty() ? "\n" + text : juce::String()));
}

// ---- One station's view: its tab and its mirrors, laid out by a callback ------------------------------------------
class ChainRow::View : public juce::Component
{
public:
    View(Station s, int order)
        : tab(s, isChip(s))
    {
        setTitle(stationName(s));
        setExplicitFocusOrder(order);
        add(tab);
    }
    void add(juce::Component& c)
    {
        c.setExplicitFocusOrder(++children);
        addAndMakeVisible(c);
    }
    void resized() override
    {
        if (layout)
            layout(getLocalBounds());
    }
    void paint(juce::Graphics& g) override
    {
        if (painter)
            painter(g);
    }
    StationTab tab;
    std::function<void(juce::Rectangle<int>)> layout;
    std::function<void(juce::Graphics&)> painter;

private:
    int children = 0;
};

// ---- ChainRow ------------------------------------------------------------------------------------------------------
ChainRow::ChainRow(UiModel& m)
    : model(m), trim(m, pid::input, "Trim"), split(m, pid::splitFreq, "Split"), blend(m, pid::blend, "Blend"),
      drive(m, pid::drive, "Drive"), ampLevel(m, pid::ampLevel, "Amp"), cleanLevel(m, pid::cleanLevel, "Clean"),
      lowGlue(m, pid::lowGlue, "Low Glue"), outputLevel(m, pid::output, "Level"), compLamp(m, pid::compOn, {}),
      envLamp(m, pid::envOn, {}), irKey(m, pid::irEnabled, "IR"), eqOn(m, pid::eqOn, "On", "Off"), mute(m, pid::outputMute, "Mute"),
      modeKeys(m, pid::mode, "Mode", { "Split", "Blend", "Amp", "DI" })
{
    setTitle("Chain");
    setDescription("The signal chain: each station or chip opens its page");
    for (auto s : allStations)
    {
        auto view = std::make_unique<View>(s, (int) s + 1);
        tabs[(size_t) s] = &view->tab;
        view->tab.onClick = [this, s]
        {
            if (onStationSelected)
                onStationSelected(s);
        };
        addAndMakeVisible(*view);
        views[(size_t) s] = std::move(view);
    }
    for (auto* key : { &compLamp, &envLamp, &irKey, &eqOn, &mute })
        style::setKeyKind(*key, style::KeyKind::latch);
    // The Comp and Env filter on/off keys sit over their chip's lamp (the chip draws it).
    compLamp.overlay = envLamp.overlay = true;
    compLamp.setTooltip("Comp on/off");
    envLamp.setTooltip("Env filter on/off");
    ampLevel.token = Token::bandAmp;
    cleanLevel.token = Token::bandClean;
    lowGlue.token = Token::bandClean;
    inputMeter.setTitle("Input level");
    outputMeter.setTitle("Output level");
    compGr.setTitle("Comp gain reduction");
    for (auto* label : { &diBadge, &captureName, &captureState, &cleanCaption })
    {
        label->setInterceptsMouseClicks(false, false);
        label->setFont(juce::FontOptions(12.0f));
        label->setMinimumHorizontalScale(1.0f);
    }

    // Input: Trim + meter, the Calibrate key (lit while uncalibrated; its text never changes).
    {
        auto& v = *views[(size_t) Station::input];
        calibrateKey.setTitle("Calibrate");
        calibrateKey.onClick = [this] { model.requestCalibration(); };
        v.add(trim);
        v.add(inputMeter);
        v.add(calibrateKey);
        v.layout = [this, &v](juce::Rectangle<int>)
        {
            v.tab.setBounds(2, grooveTop + 2, 98, grooveHeight - 4);
            trim.setBounds(6, 48, 60, 72);
            inputMeter.setBounds(76, 52, 8, 60);
            calibrateKey.setBounds(6, 128, 92, 24);
        };
    }
    // Pre tray: Comp (lamp, Amount, a GR mini bar) and Env filter (lamp, Sound).
    for (auto s : { Station::comp, Station::envFilter })
    {
        auto& v = *views[(size_t) s];
        auto& lamp = s == Station::comp ? compLamp : envLamp;
        v.add(lamp);
        if (s == Station::comp)
            v.add(compGr);
        v.layout = [this, &v, &lamp, s](juce::Rectangle<int> r)
        {
            v.tab.setBounds(2, 4, r.getWidth() - 4, chipHeight);
            lamp.setBounds(4, 4 + chipHeight / 2 - 10, 18, 20); // over the chip's lamp
            if (s == Station::comp)
                compGr.setBounds(22, 4 + chipHeight - 6, r.getWidth() - 30, 3);
        };
    }
    // Split: the Split knob (Blend's in Blend mode, where Split does nothing) and the Mode keys.
    {
        auto& v = *views[(size_t) Station::split];
        v.add(split);
        v.add(blend);
        v.add(modeKeys);
        modeKeys.onChange = [this](int mode)
        {
            split.setVisible(mode != pid::modeBlend);
            blend.setVisible(mode == pid::modeBlend);
            updateLanes();
        };
        modeKeys.onChange(modeKeys.getIndex());
        v.layout = [this, &v](juce::Rectangle<int>)
        {
            v.tab.setBounds(2, grooveTop + 2, 100, grooveHeight - 4);
            split.setBounds(4, 48, 62, 76);
            blend.setBounds(split.getBounds());
            modeKeys.setBounds(70, 46, 48, 88);
        };
    }
    // Amp + Cab: the capture box (name, format or a warning, the IR key), Drive, the amp lane's level; under it the
    // clean lane (Low Glue, Clean level); both meet at the sum node.
    {
        auto& v = *views[(size_t) Station::ampCab];
        captureName.setFont(juce::FontOptions(14.0f).withStyle("Bold"));
        // Its text ("CLEAN BAND" or "DI") follows what plays: updateLanes().
        cleanCaption.setFont(juce::FontOptions(12.0f).withStyle("Bold"));
        v.add(captureName);
        v.add(captureState);
        v.add(irKey);
        v.add(drive);
        v.add(ampLevel);
        v.add(cleanCaption);
        v.add(lowGlue);
        v.add(cleanLevel);
        v.layout = [this, &v](juce::Rectangle<int>)
        {
            v.tab.setBounds(8, grooveTop + 2, 150, grooveHeight - 4);
            captureName.setBounds(26, 50, 164, 20);
            captureState.setBounds(26, 72, 124, 18);
            irKey.setBounds(152, 72, 40, 20);
            drive.setBounds(204, 44, 62, 72);
            ampLevel.setBounds(300, 44, 62, 72);
            cleanCaption.setBounds(20, 124, 92, 20);
            lowGlue.setBounds(204, 114, 62, 66);
            cleanLevel.setBounds(300, 114, 62, 66);
        };
        v.painter = [this, &v](juce::Graphics& g)
        {
            // The capture box.
            const auto box = juce::Rectangle<float>(20.0f, 46.0f, 178.0f, 50.0f);
            g.setColour(tokenColour(v, Token::surfaceSunken));
            g.fillRoundedRectangle(box, 3.0f);
            g.setColour(tokenColour(v, captureWarning ? Token::warning : Token::outline));
            g.drawRoundedRectangle(box, 3.0f, captureWarning ? 1.5f : 1.0f);

            // The two bands as one signal path: the signal forks on the left, the amp lane runs through the capture,
            // Drive and the amp level, the clean lane through Low Glue and the clean level, and they meet at the sum
            // node on the right. A lane stops at each control on it and carries on after it, never under it.
            const auto knobSpan = [](const MirrorKnob& knob)
            {
                const auto area = knob.getBounds().toFloat().withTrimmedBottom(26.0f);
                const float reach = (juce::jmin(area.getWidth(), area.getHeight()) - 4.0f) * 0.5f + 3.0f;
                return juce::Range<float>(area.getCentreX() - reach, area.getCentreX() + reach);
            };
            const auto laneY = [](const MirrorKnob& knob) { return knob.getBounds().toFloat().withTrimmedBottom(26.0f).getCentreY(); };
            const float forkX = 9.0f, sumX = 372.0f, node = 6.0f, bend = 5.0f;
            const float ampY = laneY(drive), cleanY = laneY(lowGlue), midY = (ampY + cleanY) * 0.5f;
            const auto lane = [&](float y, float direction, std::initializer_list<juce::Range<float>> stops)
            {
                juce::Path p;
                p.startNewSubPath(forkX, midY);
                p.lineTo(forkX, y - direction * bend);
                p.quadraticTo(forkX, y, forkX + bend, y);
                for (const auto& stop : stops)
                {
                    p.lineTo(stop.getStart(), y);
                    p.startNewSubPath(stop.getEnd(), y);
                }
                p.lineTo(sumX - bend, y);
                p.quadraticTo(sumX, y, sumX, y - direction * bend);
                p.lineTo(sumX, midY + direction * node);
                return p;
            };
            const juce::PathStrokeType stroke(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::butt);
            constexpr float live = 0.6f, idle = 0.14f; // a lane that isn't playing now stays as a faint trace
            g.setColour(tokenColour(v, Token::bandAmp).withAlpha(lanes != LaneState::di ? live : idle));
            g.strokePath(lane(ampY, -1.0f, { { box.getX(), box.getRight() }, knobSpan(drive), knobSpan(ampLevel) }), stroke);
            g.setColour(tokenColour(v, Token::bandClean).withAlpha(lanes != LaneState::ampOnly ? live : idle));
            const float captionX = (float) cleanCaption.getX();
            const float captionEnd = captionX + juce::GlyphArrangement::getStringWidth(cleanCaption.getFont(), cleanCaption.getText()) + 12.0f;
            g.strokePath(lane(cleanY, 1.0f, { { captionX, captionEnd }, knobSpan(lowGlue), knobSpan(cleanLevel) }), stroke);
            // In from Split, the fork, the sum node, and out to the EQ.
            g.setColour(tokenColour(v, Token::engrave).withAlpha(0.7f));
            g.drawLine(2.0f, midY, forkX, midY, 1.5f);
            g.drawLine(sumX + node, midY, (float) v.getWidth() - 2.0f, midY, 1.5f);
            g.setColour(tokenColour(v, Token::ink));
            g.fillEllipse(forkX - 2.5f, midY - 2.5f, 5.0f, 5.0f);
            g.drawEllipse(sumX - node, midY - node, node * 2.0f, node * 2.0f, 1.5f);
            g.drawLine(sumX - 3.0f, midY, sumX + 3.0f, midY, 1.2f);
            g.drawLine(sumX, midY - 3.0f, sumX, midY + 3.0f, 1.2f);
        };
    }
    // EQ: On and the mini curve.
    {
        auto& v = *views[(size_t) Station::eq];
        v.add(eqOn);
        v.layout = [this, &v](juce::Rectangle<int>)
        {
            v.tab.setBounds(2, grooveTop + 2, 58, grooveHeight - 4);
            eqOn.setBounds(62, grooveTop + 4, 44, grooveHeight - 8);
            updateEqCurve();
        };
        v.painter = [this, &v](juce::Graphics& g)
        {
            const auto box = juce::Rectangle<float>(4.0f, 50.0f, 104.0f, 56.0f);
            g.setColour(tokenColour(v, Token::surfaceSunken));
            g.fillRoundedRectangle(box, 3.0f);
            g.setColour(tokenColour(v, Token::outline));
            g.drawRoundedRectangle(box, 3.0f, 1.0f);
            g.setColour(tokenColour(v, eqOn.isOn() ? Token::accent : Token::inkMuted));
            g.strokePath(eqCurve, juce::PathStrokeType(1.5f));
        };
    }
    // Post tray: Translate (no on key in 1.0: its chip's lamp is lit while Amount is above 0).
    {
        auto& v = *views[(size_t) Station::translate];
        v.layout = [&v](juce::Rectangle<int> r) { v.tab.setBounds(2, 4, r.getWidth() - 4, chipHeight); };
    }
    // Output: Level + meter, Mute, the LIMIT lamp (grey while the limiter is off), the gate lamp while the gate is on,
    // the NaN lamp only when it tripped, a Safe DI / True DI badge while on.
    {
        auto& v = *views[(size_t) Station::output];
        diBadge.setFont(juce::FontOptions(11.0f).withStyle("Bold"));
        diBadge.setJustificationType(juce::Justification::centred);
        v.add(outputLevel);
        v.add(outputMeter);
        v.add(mute);
        v.add(limitLamp);
        v.add(gateLamp);
        v.add(nanLamp);
        v.add(diBadge);
        v.layout = [this, &v](juce::Rectangle<int>)
        {
            v.tab.setBounds(8, grooveTop + 2, 110, grooveHeight - 4);
            outputLevel.setBounds(6, 48, 64, 76);
            outputMeter.setBounds(74, 52, 8, 64);
            mute.setBounds(90, 48, 64, 22);
            limitLamp.setBounds(90, 74, 68, 16);
            gateLamp.setBounds(90, 92, 68, 16);
            nanLamp.setBounds(90, 110, 68, 16);
            diBadge.setBounds(8, 134, 146, 18);
        };
    }

    setSelected(Station::input);
    refresh(true);
}

ChainRow::~ChainRow() = default;

void ChainRow::setSelected(Station station)
{
    selected = station;
    for (auto s : allStations)
        tabs[(size_t) s]->setToggleState(s == station, juce::dontSendNotification);
    repaint();
}

juce::Component& ChainRow::getStationView(Station station) noexcept
{
    return *views[(size_t) station];
}

juce::Rectangle<int> ChainRow::getTabBounds(Station station) const
{
    if (!isChip(station))
        return views[(size_t) station]->getBounds().withTop(tabTop).withBottom(getHeight());
    const auto& tray = station == Station::translate ? postTray : preTray;
    const float sx = (float) getWidth() / (float) baseWidth;
    return juce::Rectangle<int>(juce::roundToInt((float) tray.x * sx), grooveTop + grooveHeight, tray.width, 0).withBottom(getHeight());
}

std::vector<juce::Component*> ChainRow::getMirrors()
{
    return { &trim, &split, &blend, &drive, &ampLevel, &cleanLevel, &lowGlue, &outputLevel,
             &compLamp, &envLamp, &irKey, &eqOn, &mute, &modeKeys };
}

void ChainRow::updateCapture()
{
    using State = UiModel::SlotState;
    const auto capture = model.getSlotInfo(UiModel::Slot::model);
    const auto ir = model.getSlotInfo(UiModel::Slot::ir);
    captureWarning = UiModel::needsLocate(capture.state);
    juce::String name, state;
    switch (capture.state)
    {
        case State::empty: name = "No capture"; state = "DI only"; break;
        case State::loaded: name = capture.name; state = capture.summary; break;
        case State::missing: name = "Missing: " + capture.name; state = "Locate it on the page"; break;
        case State::failed: name = "Didn't load: " + capture.name; state = capture.detail; break;
        case State::changed: name = capture.name; state = "Changed since saved"; break;
    }
    if (captureName.getText() != name)
        captureName.setText(name, juce::dontSendNotification);
    if (captureState.getText() != state)
        captureState.setText(state, juce::dontSendNotification);
    captureName.setColour(juce::Label::textColourId, tokenColour(*this, captureWarning ? Token::warning : Token::ink));
    captureState.setColour(juce::Label::textColourId, tokenColour(*this, captureWarning ? Token::warning : Token::inkMuted));
    irKey.setTooltip(ir.state == State::loaded ? "Cab IR: " + ir.name
                     : UiModel::needsLocate(ir.state) ? "Cab IR missing: " + ir.name : juce::String("No cab IR loaded"));
    irKey.setColour(juce::TextButton::textColourOffId,
                    tokenColour(*this, UiModel::needsLocate(ir.state) ? Token::warning : Token::ink));
    capturePlays = capture.state == State::loaded || capture.state == State::changed;
    views[(size_t) Station::ampCab]->repaint();
}

// The lanes show what plays (engine::ModeMix): both bands in Split and Blend; the amp alone in Amp; the untouched DI in
// DI mode, with Safe DI or True DI on, or with no capture playing. An idle lane and its knobs dim (they still work).
void ChainRow::updateLanes()
{
    const int mode = juce::roundToInt(model.getValue(pid::mode));
    const bool di = mode == pid::modeDi || !capturePlays || model.getValue(pid::safeDi) > 0.5f || model.getValue(pid::trueDi) > 0.5f;
    const auto now = di ? LaneState::di : mode == pid::modeAmp ? LaneState::ampOnly : LaneState::bands;
    if (now == lanes && lanesShown)
        return;
    lanes = now;
    lanesShown = true;
    constexpr float idle = 0.35f;
    for (auto* knob : { &drive, &ampLevel })
        knob->setAlpha(lanes != LaneState::di ? 1.0f : idle);
    for (auto* knob : { &lowGlue, &cleanLevel })
        knob->setAlpha(lanes == LaneState::bands ? 1.0f : idle);
    cleanCaption.setText(lanes == LaneState::di ? "DI" : "CLEAN BAND", juce::dontSendNotification);
    cleanCaption.setAlpha(lanes == LaneState::ampOnly ? idle : 1.0f);
    views[(size_t) Station::ampCab]->repaint();
}

// The accessible names say what the station shows: "Comp, on, 6.0 dB, GR 2.1 dB".
void ChainRow::updateNames()
{
    const auto valueOf = [this](const char* id)
    {
        auto* parameter = model.findParameter(id);
        return parameter != nullptr ? parameter->getText(parameter->getValue(), 32).trim()
                                          + (parameter->getLabel().isNotEmpty() && !parameter->getText(parameter->getValue(), 32).trim().endsWith(parameter->getLabel())
                                                 ? " " + parameter->getLabel() : juce::String())
                                    : juce::String();
    };
    const auto onOff = [this](const char* id) { return juce::String(model.getValue(id) > 0.5f ? "on" : "off"); };
    const auto& r = model.getReadings();
    const auto gr = juce::String(std::abs(r.compGainReductionDb), 1);
    std::array<juce::String, std::size(allStations)> names;
    names[(size_t) Station::input] = "Input, trim " + valueOf(pid::input) + (model.isCalibrated() ? ", calibrated" : ", not calibrated");
    names[(size_t) Station::comp] = "Comp, " + onOff(pid::compOn) + ", " + valueOf(pid::compAmount) + ", GR " + gr + " dB";
    names[(size_t) Station::envFilter] = "Env filter, " + onOff(pid::envOn) + ", " + valueOf(pid::envSound);
    names[(size_t) Station::split] = "Split, " + valueOf(pid::mode) + " mode, "
                                     + (juce::roundToInt(model.getValue(pid::mode)) == pid::modeBlend ? "Blend " + valueOf(pid::blend)
                                                                                                         : valueOf(pid::splitFreq));
    names[(size_t) Station::ampCab] = "Amp + Cab, " + captureName.getText() + ", IR " + onOff(pid::irEnabled);
    names[(size_t) Station::eq] = "EQ, " + onOff(pid::eqOn);
    names[(size_t) Station::translate] = "Translate, " + valueOf(pid::translateAmount);
    names[(size_t) Station::output] = "Output, " + valueOf(pid::output) + (model.getValue(pid::outputMute) > 0.5f ? ", muted" : "");
    for (auto s : allStations)
        if (tabs[(size_t) s]->getTitle() != names[(size_t) s])
            tabs[(size_t) s]->setTitle(names[(size_t) s]);

    // The chips' second line.
    tabs[(size_t) Station::comp]->setValue(valueOf(pid::compAmount));
    tabs[(size_t) Station::envFilter]->setValue(valueOf(pid::envSound));
    tabs[(size_t) Station::translate]->setValue(valueOf(pid::translateAmount));
}

// The chips' lamps: the effect is on (Translate: Amount above 0, it has no on key in 1.0).
void ChainRow::updateChipLamps()
{
    const std::pair<Station, bool> lamps[] { { Station::comp, model.getValue(pid::compOn) > 0.5f },
                                             { Station::envFilter, model.getValue(pid::envOn) > 0.5f },
                                             { Station::translate, model.getValue(pid::translateAmount) > 0.05f } };
    for (const auto& [station, on] : lamps)
    {
        auto& tab = *tabs[(size_t) station];
        if ((bool) tab.getProperties().getWithDefault(chipLampProperty, !on) != on)
            setChipLamp(tab, on);
    }
}

// The EQ station's mini curve: the four bands as bumps on a flat line (a readout; the page has the real curve).
void ChainRow::updateEqCurve()
{
    const std::array<float, 5> now { model.getValue(pid::eqOn), model.getValue(pid::eqBass), model.getValue(pid::eqLowMid),
                                     model.getValue(pid::eqHighMid), model.getValue(pid::eqTreble) };
    if (now == eqShown && !eqCurve.isEmpty())
        return;
    eqShown = now;
    eqCurve.clear();
    const juce::Rectangle<float> box(8.0f, 54.0f, 96.0f, 48.0f);
    const std::array<float, 4> centres { 0.08f, 0.38f, 0.66f, 0.95f };
    for (int i = 0; i <= 48; ++i)
    {
        const float t = (float) i / 48.0f;
        float db = 0.0f;
        for (size_t b = 0; b < centres.size(); ++b)
        {
            const float d = (t - centres[b]) / (b == 0 || b == 3 ? 0.25f : 0.12f);
            db += now[b + 1] * std::exp(-d * d);
        }
        const float y = box.getCentreY() - juce::jlimit(-1.0f, 1.0f, db / 15.0f) * box.getHeight() * 0.45f;
        const float x = box.getX() + t * box.getWidth();
        if (i == 0)
            eqCurve.startNewSubPath(x, y);
        else
            eqCurve.lineTo(x, y);
    }
    views[(size_t) Station::eq]->repaint();
}

void ChainRow::refresh(bool slow)
{
    const auto& r = model.getReadings();
    inputMeter.setLevel(MeterBar::fromDb(r.inputDb));
    outputMeter.setLevel(MeterBar::fromDb(r.outputDb));
    compGr.setLevel(std::abs(r.compGainReductionDb) / 20.0f);
    const bool limiterOn = model.getValue(pid::limiterOn) > 0.5f;
    limitLamp.setOn(limiterOn && std::abs(r.limiterReductionDb) > 0.05f);
    limitLamp.setAlpha(limiterOn ? 1.0f : 0.4f);
    const bool gateOn = model.getValue(pid::gateOn) > 0.5f;
    if (gateLamp.isVisible() != gateOn)
        gateLamp.setVisible(gateOn);
    gateLamp.setOn(r.gateOpen);
    if (nanLamp.isVisible() != r.nanFlag)
        nanLamp.setVisible(r.nanFlag);
    nanLamp.setOn(r.nanFlag);
    updateChipLamps();
    if (!slow)
        return;

    const bool safe = model.getValue(pid::safeDi) > 0.5f, trueDi = model.getValue(pid::trueDi) > 0.5f;
    const juce::String badge = trueDi && safe ? "SAFE DI + TRUE DI" : trueDi ? "TRUE DI" : safe ? "SAFE DI" : "";
    if (diBadge.getText() != badge)
        diBadge.setText(badge, juce::dontSendNotification);
    diBadge.setVisible(badge.isNotEmpty());
    diBadge.setColour(juce::Label::textColourId, tokenColour(*this, Token::warning));
    diBadge.setColour(juce::Label::outlineColourId, tokenColour(*this, Token::warning));

    const bool calibrated = model.isCalibrated();
    calibrateKey.setToggleState(!calibrated, juce::dontSendNotification);
    calibrateKey.setColour(juce::TextButton::textColourOffId, tokenColour(*this, calibrated ? Token::inkMuted : Token::accentStrong));
    calibrateKey.setTooltip(calibrated ? "Calibrated for " + model.getActiveProfileName() + ". Calibrate again or another bass."
                                       : "Not calibrated: Comp and Drive assume a loudest note of -12 dBFS. Calibrate takes under a minute.");
    calibrateKey.setDescription(calibrateKey.getTooltip());

    updateCapture();
    updateLanes();
    updateNames();
    updateEqCurve();
}

void ChainRow::paint(juce::Graphics& g)
{
    const float sx = (float) getWidth() / (float) baseWidth;
    // The groove: one recessed channel the whole width, with engraved dividers between the stations.
    // The panel draws the selected station's tab (one shape with its page) under this row. A station's tab rises
    // through the groove, so the groove and the dividers beside it stop there; a chip's tray tab stays under it.
    const auto tab = getTabBounds(selected);
    const bool throughGroove = !isChip(selected);
    {
        juce::Graphics::ScopedSaveState state(g);
        if (throughGroove)
            g.excludeClipRegion(tab);
        const auto groove = juce::Rectangle<float>(0.0f, (float) grooveTop, (float) getWidth(), (float) grooveHeight);
        g.setColour(tokenColour(*this, Token::surfaceSunken));
        g.fillRect(groove);
        g.setColour(tokenColour(*this, Token::outline));
        g.fillRect(groove.withHeight(1.0f));
        g.setColour(tokenColour(*this, Token::surfaceRaised));
        g.fillRect(groove.withY(groove.getBottom() - 1.0f).withHeight(1.0f));
        for (const auto x : dividers)
        {
            const float px = (float) x * sx;
            if (throughGroove && px > (float) tab.getX() - 6.0f && px < (float) tab.getRight() + 4.0f)
                continue;
            g.setColour(tokenColour(*this, Token::outline).darker(0.4f));
            g.fillRect(px, groove.getY() + 4.0f, 1.0f, groove.getHeight() - 8.0f);
            g.setColour(tokenColour(*this, Token::surfaceRaised).brighter(0.1f));
            g.fillRect(px + 1.0f, groove.getY() + 4.0f, 1.0f, groove.getHeight() - 8.0f);
        }
    }
    // The trays: a quiet floor under their chips and the caption, clear of a tray tab's sides.
    g.setFont(juce::FontOptions(12.0f).withStyle("Bold"));
    for (const auto& [tray, caption] : { std::pair { preTray, "PRE  before the split" }, std::pair { postTray, "POST  after EQ" } })
    {
        const auto area = juce::Rectangle<float>((float) tray.x * sx, 96.0f, (float) tray.width, 22.0f).reduced(10.0f, 0.0f);
        g.setColour(tokenColour(*this, Token::outline));
        g.fillRect(area.withY(area.getBottom()).withHeight(1.0f));
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.drawText(caption, area, juce::Justification::centredLeft, true);
    }
}

void ChainRow::resized()
{
    const float sx = (float) getWidth() / (float) baseWidth;
    for (auto s : allStations)
    {
        const auto& column = columns[(size_t) s];
        const int height = isChip(s) ? chipHeight + 10 : getHeight();
        views[(size_t) s]->setBounds(juce::roundToInt((float) column.x * sx), 0, column.width, height);
    }
}
} // namespace umbriel::ui
