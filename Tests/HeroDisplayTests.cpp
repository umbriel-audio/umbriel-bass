// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The hero display (N19) on the real processor's parameters, headless: the Split line maps pixels to Hz on the log
// axis and writes splitFreq as one host gesture, resets on double-click and steps with the keyboard; the band handles
// write cleanLevel / ampLevel and show -inf at the bottom; the open-string ticks sit at their frequencies; sum health
// interpolates splitNotchDb in log Split for a synthetic table; the Listen buttons drive the UiModel's listen seam;
// the sonar draws from the injected tap without allocating per frame, at most 30 fps, idles on a silent input and
// stops when hidden; the new controls are named and valued for screen readers (the Listen buttons checkable).

#include <algorithm>
#include <cmath>
#include <limits>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/HeroDisplay.h"
#include "ui/MainPanel.h"
#include "ui/UiSettings.h"

namespace
{
using umbriel::ui::HeroDisplay;
using umbriel::ui::ParameterHandle;
using umbriel::ui::UiModel;
using ListenMode = UiModel::ListenMode;
namespace ids = umbriel::ui::ids;
namespace pid = umbriel::params;

struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-hero-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

class GestureCounter : public juce::AudioProcessorListener
{
public:
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int) override { ++begins; }
    void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override { ++ends; }
    int begins = 0, ends = 0;
};

// A mouse event on `c` at a point given in `reference`'s coordinates (where the display maps values).
juce::MouseEvent mouseAt(juce::Component& c, juce::Component& reference, juce::Point<float> inReference,
                         juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier, int clicks = 1,
                         juce::Time downTime = juce::Time::getCurrentTime(), int heldMs = 0)
{
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto local = c.getLocalPoint(&reference, inReference);
    const auto eventTime = downTime + juce::RelativeTime::milliseconds(heldMs);
    return juce::MouseEvent(source, local, mods, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &c,
                            &c, eventTime, local, downTime, clicks, false);
}

// The real editor in a native window, torn down as a host would.
struct WindowedEditor
{
    explicit WindowedEditor(UmbrielProcessor& p) : processor(p)
    {
        editor.reset(dynamic_cast<UmbrielEditor*>(processor.createEditorIfNeeded()));
        if (editor == nullptr)
            return;
        window.setSize(editor->getWidth(), editor->getHeight());
        window.addAndMakeVisible(*editor);
        window.addToDesktop(0);
        window.setVisible(true);
    }

    ~WindowedEditor()
    {
        if (editor != nullptr)
        {
            window.removeChildComponent(editor.get());
            processor.editorBeingDeleted(editor.get());
            editor.reset();
        }
        window.removeFromDesktop();
    }

    UmbrielProcessor& processor;
    juce::Component window;
    std::unique_ptr<UmbrielEditor> editor;
};

// A 48 kHz sine that hands out only what the test made "available", like a real-time tap.
struct SineTap
{
    double hz = 100.0, amplitude = 0.251, phase = 0.0; // -12 dBFS
    int available = 0;
    juce::int64 read = 0;

    int operator()(float* dest, int maxSamples)
    {
        const int n = juce::jmin(maxSamples, available);
        const double step = juce::MathConstants<double>::twoPi * hz / UiModel::sonarSampleRate;
        for (int i = 0; i < n; ++i)
        {
            dest[i] = (float) (amplitude * std::sin(phase));
            phase += step;
        }
        available -= n;
        read += n;
        return n;
    }
};

engine::autoalign::Table syntheticTable()
{
    engine::autoalign::Table t;
    t.valid = true;
    t.measured = true;
    const std::array<double, 10> grid { 50.0, 70.0, 100.0, 150.0, 200.0, 300.0, 400.0, 600.0, 800.0, 1000.0 };
    for (size_t i = 0; i < grid.size(); ++i)
    {
        t.gridHz[i] = grid[i];
        t.splitNotchDb[2 * i] = 10.0;    // LR2: deliberately different, so the slope is proven to select
        t.splitNotchDb[2 * i + 1] = 0.5; // LR4
    }
    t.splitNotchDb[2 * 2 + 1] = 1.0; // 100 Hz, LR4
    t.splitNotchDb[2 * 3 + 1] = 3.0; // 150 Hz, LR4
    t.splitNotchDb[2 * 6 + 1] = std::numeric_limits<double>::infinity(); // 400 Hz, LR4: not predicted
    t.blendNotchDb = 0.04;
    return t;
}

double colourDistance(juce::Colour a, juce::Colour b)
{
    return std::abs(a.getRed() - b.getRed()) + std::abs(a.getGreen() - b.getGreen()) + std::abs(a.getBlue() - b.getBlue());
}

class HeroDisplayTests : public juce::UnitTest
{
public:
    HeroDisplayTests() : juce::UnitTest("Hero display", "HeroDisplay") {}

    void runTest() override
    {
        ScratchDir settingsDir;
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting(settingsDir.dir);
        splitDrag();
        splitDoubleClickAndKeys();
        bandHandles();
        openStringTicks();
        sumHealth();
        listenButtons();
        sonarFromTap();
        sonarIdlesOnSilentInput();
        sonarPacingAndVisibility();
        accessibility();
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting({});
    }

private:
    static constexpr int heroWidth = 744, heroHeight = 224;

    // The axis position of hz in the sonar, at a height inside the plot.
    static juce::Point<float> at(HeroDisplay& hero, double hz, float y = 60.0f)
    {
        return { hero.getAxis().xAt(hz), y };
    }

    void splitDrag()
    {
        beginTest("Dragging the Split line maps pixels to Hz on the log axis and writes splitFreq as one gesture");
        UmbrielProcessor processor;
        GestureCounter gestures;
        processor.addListener(&gestures);
        {
            UiModel model(processor);
            model.setValue(ids::mode, (float) pid::modeSplit);
            umbriel::ui::MainPanel panel(model);
            panel.setBounds(0, 0, umbriel::ui::MainPanel::preferredWidth, umbriel::ui::MainPanel::preferredHeight);
            auto& hero = panel.getHero();
            gestures.begins = gestures.ends = 0;
            auto& sonar = hero.getSonar();
            auto& line = hero.getSplitHandle();
            expect(line.isBound() && sonar.getWidth() > 300, "precondition: the line is bound and the plot laid out");
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 150.0f, 0.01f, "precondition: Split 150 Hz");

            // The handle sits on the value.
            expectWithinAbsoluteError((float) line.getBounds().getCentreX() - (float) sonar.getX(),
                                      hero.getAxis().xAt(150.0), 1.0f, "the line is drawn at 150 Hz");

            const auto downTime = juce::Time::getCurrentTime();
            line.mouseDown(mouseAt(line, sonar, at(hero, 150.0), juce::ModifierKeys::leftButtonModifier, 1, downTime));
            expectEquals(gestures.begins, 1, "the grab begins one gesture");
            // Halfway between 100 and 400 Hz in pixels is 200 Hz on a log axis (a linear one would say 250).
            const float midX = 0.5f * (hero.getAxis().xAt(100.0) + hero.getAxis().xAt(400.0));
            line.mouseDrag(mouseAt(line, sonar, { midX, 60.0f }, juce::ModifierKeys::leftButtonModifier, 1, downTime, 50));
            const float mid = model.getValue(ids::splitFreq);
            logMessage("  halfway between the 100 and 400 Hz pixels: " + juce::String(mid, 1) + " Hz");
            expectWithinAbsoluteError(mid, 200.0f, 3.0f, "log axis: the pixel midpoint of 100-400 Hz is 200 Hz");
            line.mouseDrag(mouseAt(line, sonar, at(hero, 400.0), juce::ModifierKeys::leftButtonModifier, 1, downTime, 100));
            line.mouseDrag(mouseAt(line, sonar, at(hero, 5000.0), juce::ModifierKeys::leftButtonModifier, 1, downTime, 150));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 1000.0f, 0.5f, "dragging past the end stops at 1000 Hz");
            line.mouseDrag(mouseAt(line, sonar, at(hero, 400.0), juce::ModifierKeys::leftButtonModifier, 1, downTime, 200));
            line.mouseUp(mouseAt(line, sonar, at(hero, 400.0), juce::ModifierKeys::leftButtonModifier, 1, downTime, 250));
            const float end = model.getValue(ids::splitFreq);
            expectWithinAbsoluteError(end, 400.0f, 6.0f, "the line ends at the 400 Hz pixel");
            expectEquals(gestures.begins, 1, "one gesture for the whole drag");
            expectEquals(gestures.ends, 1, "and it ends on release");
            expectWithinAbsoluteError((float) line.getBounds().getCentreX() - (float) sonar.getX(),
                                      hero.getAxis().xAt(end), 1.0f, "the line follows the value");
            if (auto* knob = panel.findControl(ids::splitFreq))
                expectWithinAbsoluteError((float) knob->getSlider().getValue(), end, 0.5f,
                                          "the Split module's knob shows the same Split");
            else
                expect(false, "precondition: the Split module has a Split knob");

            // And the other way: the knob (or automation) moves the line.
            model.setValue(ids::splitFreq, 90.0f);
            expectWithinAbsoluteError((float) line.getBounds().getCentreX() - (float) sonar.getX(),
                                      hero.getAxis().xAt(90.0), 1.0f, "a parameter change moves the line");
            expect(hero.getContextText().contains("Clean below 90 Hz"), "the context line names the Split: " + hero.getContextText());
        }
        processor.removeListener(&gestures);
    }

    void splitDoubleClickAndKeys()
    {
        beginTest("Double-click resets Split to 150 Hz; the keyboard steps it, one gesture per key");
        UmbrielProcessor processor;
        GestureCounter gestures;
        processor.addListener(&gestures);
        {
            UiModel model(processor);
            HeroDisplay hero(model);
            hero.setBounds(0, 0, heroWidth, heroHeight);
            auto& sonar = hero.getSonar();
            auto& line = hero.getSplitHandle();
            model.setValue(ids::splitFreq, 600.0f);
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 600.0f, 0.5f, "precondition: Split moved away");
            gestures.begins = gestures.ends = 0;

            // JUCE's order (Component::internalMouseUp): down, up, down (2 clicks), up, then mouseDoubleClick.
            const auto t0 = juce::Time::getCurrentTime();
            const auto t1 = t0 + juce::RelativeTime::milliseconds(120);
            const auto p = at(hero, 600.0);
            line.mouseDown(mouseAt(line, sonar, p, juce::ModifierKeys::leftButtonModifier, 1, t0));
            line.mouseUp(mouseAt(line, sonar, p, juce::ModifierKeys::leftButtonModifier, 1, t0, 60));
            line.mouseDown(mouseAt(line, sonar, p, juce::ModifierKeys::leftButtonModifier, 2, t1));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 150.0f, 0.01f, "the second press resets to 150 Hz");
            // A wobble during the second press doesn't undo the reset (nor make the value jump before it lands).
            line.mouseDrag(mouseAt(line, sonar, at(hero, 700.0), juce::ModifierKeys::leftButtonModifier, 2, t1, 20));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 150.0f, 0.01f, "a wobble keeps 150 Hz");
            line.mouseUp(mouseAt(line, sonar, at(hero, 700.0), juce::ModifierKeys::leftButtonModifier, 2, t1, 40));
            line.mouseDoubleClick(mouseAt(line, sonar, at(hero, 700.0), juce::ModifierKeys::leftButtonModifier, 2, t1, 40));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 150.0f, 0.01f, "double-click: 150 Hz");
            expectEquals(gestures.begins, gestures.ends, "gestures stay balanced");
            expectEquals(gestures.begins, 2, "one gesture per click, none nested, none extra for the double-click");

            gestures.begins = gestures.ends = 0;
            const auto key = [&](int code, juce::ModifierKeys mods = {})
            { return line.keyPressed(juce::KeyPress(code, mods, 0)); };
            expect(key(juce::KeyPress::upKey), "Up is handled");
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 159.0f, 0.51f, "Up: a semitone (150 -> 159 Hz)");
            expect(key(juce::KeyPress::downKey));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 150.0f, 0.51f, "Down: back a semitone");
            expect(key(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 151.0f, 0.01f, "Shift: 1 Hz");
            expect(key(juce::KeyPress::pageUpKey));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 151.0f * std::sqrt(2.0f), 0.51f, "Page Up: half an octave");
            expect(key(juce::KeyPress::homeKey));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 50.0f, 0.01f, "Home: 50 Hz");
            expect(key(juce::KeyPress::leftKey));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 50.0f, 0.01f, "and no lower");
            expect(key(juce::KeyPress::endKey));
            expectWithinAbsoluteError(model.getValue(ids::splitFreq), 1000.0f, 0.01f, "End: 1000 Hz");
            expect(!key('x'), "other keys pass through");
            // Left at the minimum changes nothing, so it records no gesture.
            expectEquals(gestures.begins, 6, "one gesture per key that changes Split");
            expectEquals(gestures.ends, 6);
            expect(line.getWantsKeyboardFocus(), "the line takes keyboard focus");
        }
        processor.removeListener(&gestures);
    }

    void bandHandles()
    {
        beginTest("Band handles write Clean / Amp level by vertical drag, one gesture each, -inf at the bottom");
        UmbrielProcessor processor;
        GestureCounter gestures;
        processor.addListener(&gestures);
        {
            UiModel model(processor);
            HeroDisplay hero(model);
            hero.setBounds(0, 0, heroWidth, heroHeight);
            model.setValue(ids::mode, (float) pid::modeSplit);
            hero.refresh(false);
            auto& sonar = hero.getSonar();
            auto& clean = hero.getCleanHandle();
            auto& amp = hero.getAmpHandle();
            expect(clean.isBound() && amp.isBound(), "precondition: both handles bound");
            expect(clean.getBounds().getCentreX() < hero.getSplitHandle().getBounds().getCentreX()
                       && amp.getBounds().getCentreX() > hero.getSplitHandle().getBounds().getCentreX(),
                   "Clean sits left of the line, Amp right");
            gestures.begins = gestures.ends = 0;

            const float plotHeight = (float) sonar.getHeight();
            const float zeroY = HeroDisplay::bandYAt(0.0f, plotHeight);
            const auto t0 = juce::Time::getCurrentTime();
            const float x = (float) clean.getBounds().getCentreX() - (float) sonar.getX();
            clean.mouseDown(mouseAt(clean, sonar, { x, zeroY }, juce::ModifierKeys::leftButtonModifier, 1, t0));
            clean.mouseDrag(mouseAt(clean, sonar, { x, plotHeight + 40.0f }, juce::ModifierKeys::leftButtonModifier, 1, t0, 50));
            clean.mouseUp(mouseAt(clean, sonar, { x, plotHeight + 40.0f }, juce::ModifierKeys::leftButtonModifier, 1, t0, 90));
            expect(model.getValue(ids::cleanLevel) <= pid::bandLevelMinusInfinity, "dragged to the bottom: -inf ("
                                                                                     + juce::String(model.getValue(ids::cleanLevel)) + ")");
            expectEquals(clean.getValueText(), juce::String("-inf"), "shown as -inf");
            expectEquals(sonar.getOverlay().cleanLevelY, -1, "no level line at -inf");
            expectEquals(gestures.begins, 1, "one gesture");
            expectEquals(gestures.ends, 1);
            expect(clean.getBottom() <= sonar.getBottom() && clean.getBottom() >= sonar.getBottom() - 2,
                   "the pill rests at the bottom of the plot");

            // Amp: up by a known number of pixels from 0 dB.
            const float ax = (float) amp.getBounds().getCentreX() - (float) sonar.getX();
            const float pixels = 30.0f;
            const float expectedDb = pixels * (12.0f + 37.0f) / plotHeight;
            amp.mouseDown(mouseAt(amp, sonar, { ax, zeroY }, juce::ModifierKeys::leftButtonModifier, 1, t0));
            amp.mouseDrag(mouseAt(amp, sonar, { ax, zeroY - pixels }, juce::ModifierKeys::leftButtonModifier, 1, t0, 40));
            amp.mouseUp(mouseAt(amp, sonar, { ax, zeroY - pixels }, juce::ModifierKeys::leftButtonModifier, 1, t0, 80));
            expectWithinAbsoluteError(model.getValue(ids::ampLevel), expectedDb, 0.15f,
                                      "30 px up is " + juce::String(expectedDb, 2) + " dB");
            expect(amp.getValueText().startsWith("+") && amp.getValueText().endsWith(" dB"), "shown as +x.x dB");
            expectEquals(gestures.begins, 2, "a gesture per drag");
            expectEquals(sonar.getOverlay().ampLevelY, juce::roundToInt(HeroDisplay::bandYAt(model.getValue(ids::ampLevel), plotHeight)),
                         "the level line follows");

            // Keys: Up from -inf starts at -36 dB; Home is -inf.
            expect(clean.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
            expectWithinAbsoluteError(model.getValue(ids::cleanLevel), -36.0f, 0.01f, "Up from -inf: -36 dB");
            expect(clean.keyPressed(juce::KeyPress(juce::KeyPress::homeKey)));
            expectEquals(clean.getValueText(), juce::String("-inf"), "Home: -inf");
        }
        processor.removeListener(&gestures);
    }

    void openStringTicks()
    {
        beginTest("Open-string ticks sit at B0 30.9, E1 41.2, A1 55, D2 73.4, G2 98 Hz, and the tuner lights its string");
        UmbrielProcessor processor;
        UiModel model(processor);
        HeroDisplay hero(model);
        hero.setBounds(0, 0, heroWidth, heroHeight);
        const auto& overlay = hero.getSonar().getOverlay();
        const float width = (float) hero.getSonar().getWidth();
        expect(width > 300.0f, "precondition: laid out");
        const std::array<double, 5> hz { 30.87, 41.20, 55.0, 73.42, 98.0 };
        for (size_t i = 0; i < hz.size(); ++i)
        {
            // Independently: x = width * log(f / 25) / log(2000 / 25).
            const float expected = width * (float) (std::log(hz[i] / 25.0) / std::log(2000.0 / 25.0));
            expectWithinAbsoluteError((float) overlay.stringX[i], expected, 1.0f,
                                      juce::String(HeroDisplay::openStrings[i].name) + " tick at " + juce::String(hz[i]) + " Hz");
            expect(overlay.stringX[i] < overlay.splitX, "every open string is left of the default 150 Hz line");
        }
        expectEquals(overlay.litString, -1, "no string lit without a note");

        umbriel::analysis::TunerReading e1;
        e1.hasNote = true;
        e1.noteName = "E";
        e1.octave = 1;
        e1.hz = 41.3;
        e1.cents = 4.0;
        hero.setTuner(e1);
        expectEquals(hero.getSonar().getOverlay().litString, 1, "E1 lights the E tick");
        expectEquals(hero.getTunerText(), juce::String("E1"), "the tuner reads E1");
        expect(hero.getTunerDetail().contains("+4.0 c"), "with its cents");
        e1.noteName = "F";
        hero.setTuner(e1);
        expectEquals(hero.getSonar().getOverlay().litString, -1, "a fretted note lights none");
    }

    void sumHealth()
    {
        beginTest("Sum health interpolates splitNotchDb in log Split per slope, with honest states");
        using umbriel::ui::predictedNotchDb;
        using Chip = UmbrielProcessor::AlignChip;
        using State = umbriel::ui::SumHealth::State;
        const auto t = syntheticTable();

        // (Not "near": <windows.h> defines that as a macro.)
        const auto expectPrediction = [this](std::optional<double> v, double expected, const juce::String& what)
        {
            expect(v.has_value(), what + ": a prediction");
            if (v.has_value())
                expectWithinAbsoluteError(*v, expected, 1.0e-6, what);
        };
        expectPrediction(predictedNotchDb(t, std::sqrt(100.0 * 150.0), true), 2.0, "LR4 at the log midpoint of 100 and 150 Hz");
        expectPrediction(predictedNotchDb(t, 100.0, true), 1.0, "LR4 on a grid point");
        expectPrediction(predictedNotchDb(t, 150.0, true), 3.0, "LR4 on the next");
        expectPrediction(predictedNotchDb(t, 122.0, false), 10.0, "LR2 reads its own fits");
        expectPrediction(predictedNotchDb(t, 20.0, true), 0.5, "below the grid: clamped to its first fit");
        expectPrediction(predictedNotchDb(t, 310.0, true), 0.5, "next to a missing fit: the nearer finite one");
        expect(!predictedNotchDb(t, 390.0, true).has_value(), "nearest the missing fit: no prediction");
        expect(!predictedNotchDb({}, 150.0, true).has_value(), "no table: no prediction");

        UmbrielProcessor processor;
        UiModel model(processor);
        HeroDisplay hero(model);
        hero.setBounds(0, 0, heroWidth, heroHeight);
        model.setValue(ids::mode, (float) pid::modeSplit);
        model.setValue(ids::splitSlope, 1.0f); // LR4
        model.setValue(ids::splitFreq, 122.0f);
        const UmbrielProcessor::AlignChipInfo ok { Chip::ok, "OK", "Small dip" };

        hero.showSumHealth(t, ok);
        const double expected122 = 1.0 + 2.0 * std::log(122.0 / 100.0) / std::log(1.5); // 1.98: linear-in-Hz says 1.88
        expect(hero.getSumHealth().state == State::predicted, "predicted");
        expectWithinAbsoluteError(hero.getSumHealth().notchDb, expected122, 1.0e-6, "at 122 Hz, LR4");
        expectEquals(hero.getSumLabel().getText(), juce::String("notch 2.0 dB"), "the readout");
        expect(hero.getSumLabel().getTooltip().contains("prediction"), "the tooltip says it's the fit's prediction");
        expect(hero.getSumHealth().colour == umbriel::ui::Token::accent, "coloured as the OK chip");

        // The curve along the Split axis: deeper at 150 than at 100 Hz, nothing where the fit predicts nothing or
        // outside the Split range.
        auto& sonar = hero.getSonar();
        const auto column = [&](double hz) { return (int) std::floor(hero.getAxis().xAt(hz)); };
        const int y100 = sonar.healthCurveY(column(100.0)), y150 = sonar.healthCurveY(column(150.0));
        expect(y100 >= 0 && y150 > y100, "the curve dips further at 150 Hz (3 dB) than at 100 Hz (1 dB): "
                                             + juce::String(y100) + " vs " + juce::String(y150));
        expectEquals(sonar.healthCurveY(column(395.0)), -1, "no curve where the fit predicts nothing");
        expectEquals(sonar.healthCurveY(column(30.0)), -1, "none below the Split range");

        model.setValue(ids::splitFreq, 100.0f);
        hero.showSumHealth(t, { Chip::locked, "Locked", "" });
        expectEquals(hero.getSumLabel().getText(), juce::String("notch 1.0 dB"));
        expect(hero.getSumHealth().colour == umbriel::ui::Token::accentStrong, "coloured as the Locked chip");

        auto flat = t;
        flat.splitNotchDb[2 * 2 + 1] = 0.05;
        hero.showSumHealth(flat, { Chip::locked, "Locked", "" });
        expectEquals(hero.getSumLabel().getText(), juce::String("sum within 0.1 dB"), "under 0.1 dB reads flat");

        hero.showSumHealth(t, { Chip::off, "Phase", "Phase alignment: load a capture" });
        expectEquals(hero.getSumLabel().getText(), juce::String("not measured"), "no capture: not measured");
        expectEquals(sonar.healthCurveY(column(150.0)), -1, "and no curve");
        auto fallback = t;
        fallback.measured = false;
        hero.showSumHealth(fallback, { Chip::check, "Check", "The fit failed" });
        expectEquals(hero.getSumLabel().getText(), juce::String("not measured"), "a failure fallback isn't a prediction");
        expect(hero.getSumHealth().colour == umbriel::ui::Token::warning, "coloured as the Check chip");
        hero.showSumHealth(t, { Chip::measuring, "Measuring", "" });
        expect(hero.getSumHealth().state == State::measuring && hero.getSumLabel().getText().startsWith("measuring"));
        hero.showSumHealth(t, { Chip::manual, "Manual", "" });
        expect(hero.getSumHealth().state == State::manual, "manual Phase: no prediction claimed");

        model.setValue(ids::mode, (float) pid::modeBlend);
        hero.showSumHealth(t, ok);
        expectEquals(hero.getSumLabel().getText(), juce::String("sum within 0.1 dB"), "Blend reads the Blend fit");
        expectEquals(sonar.healthCurveY(column(150.0)), -1, "no Split curve in Blend");
        model.setValue(ids::mode, (float) pid::modeAmp);
        hero.showSumHealth(t, ok);
        expect(hero.getSumHealth().state == State::noSum, "Amp mode: no band sum");
    }

    void listenButtons()
    {
        beginTest("Listen buttons: a click latches until a second click, a hold listens while held; off when closed");
        UmbrielProcessor processor;
        UiModel model(processor);
        {
            HeroDisplay hero(model);
            hero.setBounds(0, 0, heroWidth, heroHeight);
            const auto click = [&](ListenMode which, int heldMs)
            {
                auto& button = hero.getListenButton(which);
                const auto t0 = juce::Time::getCurrentTime();
                const auto centre = button.getLocalBounds().getCentre().toFloat();
                button.mouseDown(mouseAt(button, button, centre, juce::ModifierKeys::leftButtonModifier, 1, t0));
                const auto during = model.getListenMode();
                button.mouseUp(mouseAt(button, button, centre, juce::ModifierKeys::leftButtonModifier, 1, t0, heldMs));
                return during;
            };
            expect(model.getListenMode() == ListenMode::off, "precondition: off");
            expect(click(ListenMode::soloClean, 80) == ListenMode::soloClean, "Solo Clean listens on press");
            expect(model.getListenMode() == ListenMode::soloClean, "a click latches Solo Clean");
            expect(hero.getListenButton(ListenMode::soloClean).getToggleState(), "and lights it");
            expect(click(ListenMode::soloClean, 80) == ListenMode::soloClean, "a second press keeps it while held");
            expect(model.getListenMode() == ListenMode::off, "and turns it off on release");
            expect(!hero.getListenButton(ListenMode::soloClean).getToggleState(), "unlit");

            click(ListenMode::soloAmp, 60);
            expect(model.getListenMode() == ListenMode::soloAmp, "Solo Amp");
            click(ListenMode::xray, 60);
            expect(model.getListenMode() == ListenMode::xray, "X-ray replaces Solo Amp");
            expect(!hero.getListenButton(ListenMode::soloAmp).getToggleState()
                       && hero.getListenButton(ListenMode::xray).getToggleState(), "one lit at a time");
            click(ListenMode::xray, 60);
            expect(model.getListenMode() == ListenMode::off, "X-ray off");

            expect(click(ListenMode::soloAmp, 900) == ListenMode::soloAmp, "held: listens while held");
            expect(model.getListenMode() == ListenMode::off, "a hold ends on release");

            // Keys and screen readers toggle (the button's clicked()).
            hero.listenToggled(ListenMode::xray);
            expect(model.getListenMode() == ListenMode::xray, "toggle on");
            hero.listenToggled(ListenMode::xray);
            expect(model.getListenMode() == ListenMode::off, "toggle off");

            hero.listenToggled(ListenMode::soloClean);
            expect(model.getListenMode() == ListenMode::soloClean, "precondition: latched when the display closes");
        }
        expect(model.getListenMode() == ListenMode::off, "closing the display turns Listen off (it's momentary)");
    }

    void sonarFromTap()
    {
        beginTest("The sonar draws the injected tap without allocating per frame");
        UmbrielProcessor processor;
        UiModel model(processor);
        SineTap tap;
        model.setSonarSourceForTesting([&tap](float* dest, int maxSamples) { return tap(dest, maxSamples); });
        HeroDisplay hero(model);
        hero.setBounds(0, 0, heroWidth, heroHeight);
        auto& sonar = hero.getSonar();
        const int perFrame = (int) (UiModel::sonarSampleRate / umbriel::ui::SonarView::maxFps);

        double now = 1000.0;
        const auto frame = [&]
        {
            tap.available += perFrame;
            const bool drew = sonar.advance(now);
            now += 1000.0 / umbriel::ui::SonarView::maxFps + 0.5;
            return drew;
        };
        for (int i = 0; i < 12; ++i) // fill the 8192-sample window
            frame();
        expect(tap.read >= umbriel::ui::SonarAnalyser::fftSize, "precondition: the tap was read");
        const auto& analyser = sonar.getAnalyser();
        logMessage("  100 Hz sine at -12 dBFS: level " + juce::String(analyser.levelAt(100.0), 3) + " at 100 Hz, "
                   + juce::String(analyser.levelAt(1000.0), 3) + " at 1 kHz, " + juce::String(analyser.levelAt(40.0), 3)
                   + " at 40 Hz");
        expect(analyser.levelAt(100.0) > 0.8f, "the 100 Hz column is bright");
        expect(analyser.levelAt(1000.0) < 0.1f, "1 kHz is dark");
        expect(analyser.levelAt(40.0) < 0.5f, "40 Hz is darker (resolution at the low end)");

        const auto& image = sonar.getSpectrogram();
        const auto base = umbriel::ui::tokenColour(sonar, umbriel::ui::Token::surfaceSunken);
        const int x100 = (int) std::floor(hero.getAxis().xAt(100.0)), x1k = (int) std::floor(hero.getAxis().xAt(1000.0));
        const double lit = colourDistance(image.getPixelAt(x100, 0), base), dark = colourDistance(image.getPixelAt(x1k, 0), base);
        expect(lit > 150.0 && dark < 20.0, "the newest row shows the sine: " + juce::String(lit) + " vs " + juce::String(dark));

        // Allocation-free per frame: drain, FFT, a new row and the paint.
        juce::Image canvas(juce::Image::RGB, sonar.getWidth(), sonar.getHeight(), true, juce::SoftwareImageType());
        juce::Graphics g(canvas);
        sonar.paint(g);
        const int framesBefore = sonar.getFramesDrawn();
        const auto readBefore = tap.read;
        alloc_tracker::begin(false);
        for (int i = 0; i < 30; ++i)
            frame();
        const int analysisAllocations = alloc_tracker::end();
        // JUCE's software renderer allocates a clip region for every image blit (RenderingHelpers::renderImage), so
        // the paint is held to exactly what one bare blit of the same image costs: no paths, text or buffers of its own.
        alloc_tracker::begin(false);
        for (int i = 0; i < 30; ++i)
            g.drawImageAt(sonar.getSpectrogram(), 0, 0);
        const int blitAllocations = alloc_tracker::end();
        alloc_tracker::begin(false);
        for (int i = 0; i < 30; ++i)
            sonar.paint(g);
        const int paintAllocations = alloc_tracker::end();
        alloc_tracker::begin(false);
        for (int i = 0; i < 30; ++i)
        {
            frame();
            sonar.paint(g);
        }
        const int allocations = alloc_tracker::end();
        expectEquals(sonar.getFramesDrawn() - framesBefore, 60, "precondition: 60 frames drawn");
        expect(tap.read > readBefore, "precondition: the frames read the tap");
        logMessage("  heap operations: 30 frames (read + FFT + row) " + juce::String(analysisAllocations) + "; 30 bare "
                   "blits " + juce::String(blitAllocations) + ", 30 paints " + juce::String(paintAllocations)
                   + ", 30 frames + paints " + juce::String(allocations)
                   + (alloc_tracker::coversMalloc() ? " (malloc covered)" : ""));
        expectEquals(analysisAllocations, 0, "no heap allocation in a frame's analysis");
        expectEquals(paintAllocations, blitAllocations, "the paint allocates nothing beyond JUCE's one blit");
        expectEquals(allocations, blitAllocations, "a frame plus its paint: the same");
        // 2 per blit in Release (operator new only), 7 in MSVC Debug where malloc and free are counted too.
        expect(blitAllocations <= 10 * 30, "precondition: JUCE's blit cost is a handful per blit");
        expect(colourDistance(canvas.getPixelAt(x100, 0), base) > 150.0, "the paint drew the spectrogram");

        // The tap stops: the picture fades instead of repeating the last window.
        tap.available = 0;
        for (int i = 0; i < 12; ++i)
        {
            sonar.advance(now);
            now += 40.0;
        }
        expect(analyser.levelAt(100.0) < 0.05f, "silence fades the sine out (" + juce::String(analyser.levelAt(100.0), 3) + ")");
        // Once the picture has scrolled blank, an idle display stops drawing (and repainting) until the tap speaks.
        for (int i = 0; i < sonar.getHeight() + 20; ++i)
        {
            sonar.advance(now);
            now += 40.0;
        }
        const int idleFrames = sonar.getFramesDrawn();
        for (int i = 0; i < 10; ++i)
        {
            expect(sonar.advance(now), "precondition: a frame was due");
            now += 40.0;
        }
        expectEquals(sonar.getFramesDrawn(), idleFrames, "blank and silent: no rows drawn, no repaints");
        tap.available = perFrame;
        sonar.advance(now);
        expectEquals(sonar.getFramesDrawn(), idleFrames + 1, "audio again: drawing resumes");
    }

    void sonarIdlesOnSilentInput()
    {
        beginTest("The sonar idles on a silent input that keeps arriving (below -90 dBFS), and wakes on signal");
        UmbrielProcessor processor;
        UiModel model(processor);
        SineTap tap;
        tap.amplitude = 1.0e-5; // -100 dBFS: the engine pushes every block, so silence still arrives as samples
        model.setSonarSourceForTesting([&tap](float* dest, int maxSamples) { return tap(dest, maxSamples); });
        HeroDisplay hero(model);
        hero.setBounds(0, 0, heroWidth, heroHeight);
        auto& sonar = hero.getSonar();
        const int perFrame = (int) (UiModel::sonarSampleRate / umbriel::ui::SonarView::maxFps);
        const int history = sonar.getHeight(); // one row per frame
        expect(history > 100, "precondition: the plot is laid out (" + juce::String(history) + " rows)");

        double now = 1000.0;
        const auto frame = [&]
        {
            tap.available += perFrame;
            const bool due = sonar.advance(now);
            now += 1000.0 / umbriel::ui::SonarView::maxFps + 0.5;
            return due;
        };
        for (int i = 0; i < history + 10; ++i)
            frame();
        const int idleFrames = sonar.getFramesDrawn();
        const auto readBefore = tap.read;
        bool allDue = true;
        for (int i = 0; i < 60; ++i)
            allDue = frame() && allDue;
        expect(allDue, "precondition: a frame was due every time");
        expectEquals((int) (tap.read - readBefore), 60 * perFrame, "precondition: the silent input kept arriving and was drained");
        logMessage("  -100 dBFS input: " + juce::String(idleFrames) + " frames drawn over the first " + juce::String(history + 10)
                   + " (" + juce::String(history) + " rows of history), then " + juce::String(sonar.getFramesDrawn() - idleFrames)
                   + " over 60 more");
        expect(idleFrames <= history + 2, "it went idle once the history had scrolled blank (" + juce::String(idleFrames) + " frames drawn)");
        expectEquals(sonar.getFramesDrawn(), idleFrames, "silent past the visible history: no analysis, no rows, no repaints");

        tap.amplitude = 1.0e-4; // -80 dBFS: above the floor
        frame();
        expectEquals(sonar.getFramesDrawn(), idleFrames + 1, "a -80 dBFS signal wakes it");
        tap.amplitude = 0.251;
        for (int i = 0; i < 12; ++i)
            frame();
        expectEquals(sonar.getFramesDrawn(), idleFrames + 13, "and it draws every frame while signal flows");
        expect(sonar.getAnalyser().levelAt(100.0) > 0.8f, "showing the signal");
    }

    void sonarPacingAndVisibility()
    {
        beginTest("The sonar draws at most 30 fps and its timer runs only while the display shows");
        {
            UmbrielProcessor processor;
            UiModel model(processor);
            HeroDisplay hero(model);
            hero.setBounds(0, 0, heroWidth, heroHeight);
            auto& sonar = hero.getSonar();
            expect(umbriel::ui::SonarView::frameIntervalMs >= 1000.0 / 30.0, "the timer interval is at least 1/30 s");
            int frames = 0;
            for (double t = 0.0; t < 3000.0; t += 1.0)
                frames += sonar.advance(t) ? 1 : 0;
            logMessage("  advance() called every 1 ms for 3 s: " + juce::String(frames) + " frames");
            expect(frames <= 3 * 30 + 1 && frames >= 3 * 30 - 3, "about 30 fps, never more: " + juce::String(frames));
            expect(!sonar.isRunning(), "not showing (no window): no timer");
            hero.refresh(false);
            expect(!sonar.isRunning(), "the editor's tick doesn't start it off screen");
        }

        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr && editor->getPeer() != nullptr, "precondition: the editor is in a window");
        if (editor == nullptr)
            return;
        auto& hero = editor->getMainPanel().getHero();
        auto& sonar = hero.getSonar();
        hero.refresh(false);
        expect(sonar.isShowing(), "precondition: the display shows");
        expect(sonar.isRunning(), "showing: the frame timer runs");
        expect(sonar.getFrameIntervalMs() >= 34, "at 30 fps or slower (" + juce::String(sonar.getFrameIntervalMs()) + " ms)");

        editor->setVisible(false); // a host hiding the editor: no callback reaches the display
        sonar.timerTick();
        expect(!sonar.isRunning(), "hidden: the next tick stops the timer (no analysis)");
        editor->setVisible(true);
        hero.refresh(false);
        expect(sonar.isRunning(), "shown again: the editor's tick restarts it");

        hero.setVisible(false);
        expect(!sonar.isRunning(), "the display hidden: stopped at once");
        hero.setVisible(true);
        hero.refresh(false);
        expect(sonar.isRunning(), "and back");

        editor->setDevPanelShown(true);
        sonar.timerTick();
        expect(!sonar.isRunning(), "the Dev panel in front: stopped");
        editor->setDevPanelShown(false);
    }

    void accessibility()
    {
        beginTest("The Split line, band handles and Listen buttons are named and valued for screen readers");
        UmbrielProcessor processor;
        {
            UiModel model(processor);
            HeroDisplay hero(model);
            hero.setBounds(0, 0, heroWidth, heroHeight);
            const auto check = [this](ParameterHandle& handle, const juce::String& name, const juce::String& value)
            {
                auto handler = handle.createAccessibilityHandler();
                expect(handler != nullptr && handler->getRole() == juce::AccessibilityRole::slider, name + ": a slider");
                if (handler == nullptr)
                    return;
                expectEquals(handler->getTitle(), name, name + ": accessible name");
                auto* valueInterface = handler->getValueInterface();
                expect(valueInterface != nullptr, name + ": an accessible value");
                if (valueInterface != nullptr)
                    expectEquals(valueInterface->getCurrentValueAsString(), value, name + ": accessible value");
                expect(handle.getDescription().isNotEmpty(), name + ": a description");
            };
            check(hero.getSplitHandle(), "Split", "150 Hz");
            check(hero.getCleanHandle(), "Clean level", "0.0 dB");
            model.setValue(ids::ampLevel, -37.0f);
            check(hero.getAmpHandle(), "Amp level", "-inf");

            // A screen reader sets the value as one gesture.
            auto handler = hero.getSplitHandle().createAccessibilityHandler();
            if (auto* value = handler != nullptr ? handler->getValueInterface() : nullptr)
            {
                value->setValue(220.0);
                expectWithinAbsoluteError(model.getValue(ids::splitFreq), 220.0f, 0.5f, "set through the value interface");
            }
        }

        // In the real editor's window: the main panel's accessibility walk reaches them as named, interactive
        // elements (the Accessibility category's completeness test walks the same tree).
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr && editor->getPeer() != nullptr, "precondition: the editor is in a window");
        if (editor == nullptr)
            return;
        auto& hero = editor->getMainPanel().getHero();
        juce::StringArray found;
        std::function<void(juce::Component&)> visit = [&](juce::Component& c)
        {
            if (!c.isVisible())
                return;
            if (auto* h = c.getAccessibilityHandler(); h != nullptr && !h->isIgnored())
            {
                const auto role = h->getRole();
                if (role == juce::AccessibilityRole::slider || role == juce::AccessibilityRole::button)
                    found.add(h->getTitle() + (h->getValueInterface() != nullptr
                                                   ? " = " + h->getValueInterface()->getCurrentValueAsString()
                                                   : juce::String()));
            }
            for (auto* child : c.getChildren())
                visit(*child);
        };
        visit(hero);
        logMessage("  hero display: " + found.joinIntoString(", "));
        for (const auto* expected : { "Split = ", "Clean level = ", "Amp level = ", "Solo Clean", "Solo Amp", "X-ray" })
        {
            bool any = false;
            for (const auto& entry : found)
                any = any || entry.startsWith(expected);
            expect(any, juce::String(expected) + " is in the accessibility tree");
        }

        // The Listen buttons are checkable, and checked exactly when their mode is the one listening, however it
        // got there (a latching click, a screen reader's toggle, or off again).
        const std::array<ListenMode, 3> modes { ListenMode::soloClean, ListenMode::soloAmp, ListenMode::xray };
        const auto expectChecked = [&](ListenMode active, const juce::String& when)
        {
            for (const auto mode : modes)
            {
                auto& button = hero.getListenButton(mode);
                auto* h = button.getAccessibilityHandler();
                expect(h != nullptr, when + ": " + button.getTitle() + " has an accessibility handler");
                if (h == nullptr)
                    continue;
                const auto state = h->getCurrentState();
                expect(state.isCheckable(), when + ": " + button.getTitle() + " reports itself checkable");
                expect(state.isChecked() == (mode == active), when + ": " + button.getTitle() + " reports "
                                                                  + (state.isChecked() ? "checked" : "unchecked"));
            }
        };
        // (The checked state comes from the editor's UiModel: syncListenButtons reads its listen mode.)
        expectChecked(ListenMode::off, "off");
        {
            auto& button = hero.getListenButton(ListenMode::soloAmp);
            const auto t0 = juce::Time::getCurrentTime();
            const auto centre = button.getLocalBounds().getCentre().toFloat();
            button.mouseDown(mouseAt(button, button, centre, juce::ModifierKeys::leftButtonModifier, 1, t0));
            button.mouseUp(mouseAt(button, button, centre, juce::ModifierKeys::leftButtonModifier, 1, t0, 60));
        }
        expectChecked(ListenMode::soloAmp, "Solo Amp latched by a click");
        if (auto* h = hero.getListenButton(ListenMode::xray).getAccessibilityHandler())
        {
            expect(h->getActions().invoke(juce::AccessibilityActionType::toggle), "X-ray has a toggle action");
            expectChecked(ListenMode::xray, "X-ray toggled by a screen reader");
        }
        hero.listenToggled(ListenMode::xray);
        expectChecked(ListenMode::off, "X-ray toggled off");

        juce::KeyboardFocusTraverser traverser;
        const auto order = traverser.getAllComponents(editor);
        expect(std::find(order.begin(), order.end(), &hero.getSplitHandle()) != order.end(), "Tab reaches the Split line");
        expect(std::find(order.begin(), order.end(), &hero.getAmpHandle()) != order.end(), "and the band handles");
    }
};

HeroDisplayTests heroDisplayTests;
} // namespace
