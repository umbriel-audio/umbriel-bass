// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The hero display (N19; 15 §4.1, 14 §6): the sonar low-end display with the draggable Split line, the Clean and Amp
// level handles, open-string ticks, the sum-health prediction, the Listen buttons (Solo Clean / Solo Amp / X-ray)
// and the tuner. Everything goes through the UiModel: parameters by ID (with host gestures), the sonar tap and
// the listen mode through UiModel, the auto-align table and Phase chip for sum health.

#include <array>
#include <optional>

#include "BoundControl.h"
#include "Sonar.h"
#include "Widgets.h"

namespace umbriel::ui
{
// ---- Sum health ------------------------------------------------------------------------------------------------
// The notch the phase fit predicts at splitHz for one slope: splitNotchDb interpolated linearly in log Split between
// the two grid fits around it (clamped to the grid's ends). Where one neighbour has no prediction it takes the other
// only if that is the nearer one; nullopt when there is nothing to go on.
std::optional<double> predictedNotchDb(const engine::autoalign::Table& table, double splitHz, bool lr4);

// The tuner panel's big note row (HeroDisplay::getTunerNoteLayout): the note, its octave after it, the rest for the
// cents and the flat/sharp words.
struct TunerNoteLayout
{
    juce::Rectangle<int> note, octave, rest;
};

struct SumHealth
{
    enum class State
    {
        notMeasured,  // no capture, or no measured fit (a failure fallback isn't a prediction)
        noSum,        // Amp or DI mode: the bands don't add
        measuring,
        manual,       // a Phase control is manual: the fit's prediction doesn't describe what plays
        notPredicted, // measured, but the fit predicts nothing at this Split
        predicted
    };
    State state = State::notMeasured;
    double notchDb = 0.0;
    Token colour = Token::inkMuted; // the Phase chip's colour
    juce::String text, tooltip;
};
// Below this the readout says the bands sum flat.
inline constexpr double sumFlatDb = 0.1;
// mode: the mode parameter's index (umbriel::params::modeSplit ... modeDi).
SumHealth sumHealth(const engine::autoalign::Table& table, const UmbrielProcessor::AlignChipInfo& chip, double splitHz,
                    bool lr4, int mode);
// The Phase chip's colour (shared with the Split module's chip).
Token alignChipToken(UmbrielProcessor::AlignChip chip) noexcept;

// ---- Listen ------------------------------------------------------------------------------------------------------
// The Listen buttons are momentary: a click listens until a second click (or another Listen button); holding a
// button longer than holdMs listens only while it is held. Keys and screen readers toggle.
class ListenLatch
{
public:
    using Mode = UiModel::ListenMode;
    static constexpr double holdMs = 400.0;
    Mode press(Mode current, Mode button) noexcept;
    Mode release(Mode current, Mode button, double heldMs) noexcept;
    static Mode toggle(Mode current, Mode button) noexcept { return current == button ? Mode::off : button; }

private:
    bool pressedWhileOn = false;
};

// ---- Draggable parameter handles ---------------------------------------------------------------------------------
// A handle bound to one parameter by ID: drags (relative to where it was grabbed, Shift for fine) and keys are host
// gestures (a drag is one gesture), double-click resets to the default, and screen readers get a slider with the
// name and value text. Positions map to values in `reference`'s coordinates through the owner's functions.
class ParameterHandle : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum class Style
    {
        line, // the Split line: a narrow full-height strip with a grab tab at the top
        pill, // a band level: a small labelled pill
        knob  // N3: a small moon knob (the chain row's mirrors, row/Mirror.h)
    };
    ParameterHandle(UiModel& model, const juce::String& parameterId, const juce::String& name, Style style);
    ~ParameterHandle() override;

    juce::Component* reference = nullptr;
    std::function<float(juce::Point<float>)> valueAt;       // a position in reference -> physical value
    std::function<juce::Point<float>(float)> positionOf;    // physical value -> a position in reference
    std::function<float(float value, int direction, bool fine, bool page)> step; // a key step from value
    std::function<juce::String(float)> format;              // the value text (also the accessible value)
    std::function<void()> onValueChanged;                   // the owner re-lays out
    juce::String caption;                                   // pill text before the value ("Clean")
    Token token = Token::accent;                            // pill colour

    bool isBound() const noexcept { return attachment != nullptr; }
    const juce::String& getParameterId() const noexcept { return parameterId; }
    juce::RangedAudioParameter* getParameter() const noexcept { return parameter; }
    float getValue() const;
    juce::String getValueText() const;
    void setFromUser(float physical); // one complete gesture

    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    void paint(juce::Graphics&) override;
    void focusGained(FocusChangeType) override { repaint(); }
    void focusLost(FocusChangeType) override { repaint(); }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    class ValueInterface;
    void valueChanged(float physical);
    void resetToDefault();

    UiModel& model;
    juce::String parameterId;
    Style style;
    juce::RangedAudioParameter* parameter = nullptr;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    float current = 0.0f;
    bool dragging = false, resetInDrag = false;
    float dragStartValue = 0.0f;
    juce::Point<float> dragStartPosition, grabPosition;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterHandle)
};

class HeroDisplay;

class ListenButton : public juce::TextButton
{
public:
    ListenButton(HeroDisplay& owner, UiModel::ListenMode mode, const juce::String& text);
    UiModel::ListenMode getMode() const noexcept { return mode; }
    void mouseDown(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

protected:
    using juce::TextButton::clicked;
    void clicked() override; // keys and screen readers (mouse clicks are handled in mouseDown/mouseUp)

private:
    HeroDisplay& owner;
    UiModel::ListenMode mode;
    bool mouseDriven = false;
};

// ---- The display -------------------------------------------------------------------------------------------------
class HeroDisplay : public juce::Component
{
public:
    explicit HeroDisplay(UiModel& model);
    ~HeroDisplay() override; // turns Listen off: it's momentary, and nobody can see it with the editor closed

    // Per UI tick, after UiModel::poll(). `slow` (a few times a second) also refreshes the sum health.
    void refresh(bool slow);
    void setTuner(const umbriel::analysis::TunerReading& reading);
    const juce::String& getTunerText() const noexcept { return tunerText; }
    // Sum health from a table and chip (refresh(true) passes the UiModel's; tests pass synthetic ones).
    void showSumHealth(const engine::autoalign::Table& table, const UmbrielProcessor::AlignChipInfo& chip);
    const SumHealth& getSumHealth() const noexcept { return health; }
    juce::Label& getSumLabel() noexcept { return sumLabel; }
    const juce::String& getContextText() const noexcept { return contextText; }

    // Listen (the buttons call these).
    void listenPressed(UiModel::ListenMode button);
    void listenReleased(UiModel::ListenMode button, double heldMs);
    void listenToggled(UiModel::ListenMode button);
    ListenButton& getListenButton(UiModel::ListenMode mode) noexcept;

    ParameterHandle& getSplitHandle() noexcept { return splitHandle; }
    ParameterHandle& getCleanHandle() noexcept { return cleanHandle; }
    ParameterHandle& getAmpHandle() noexcept { return ampHandle; }
    SonarView& getSonar() noexcept { return sonar; }
    // The sonar's axis, in sonar coordinates.
    FrequencyAxis getAxis() const noexcept { return { 0.0f, (float) sonar.getWidth() }; }

    struct OpenString
    {
        const char* name;
        int octave;
        double hz;
    };
    static constexpr std::array<OpenString, 5> openStrings { { { "B", 0, 30.87 },
                                                               { "E", 1, 41.20 },
                                                               { "A", 1, 55.00 },
                                                               { "D", 2, 73.42 },
                                                               { "G", 2, 98.00 } } };
    static constexpr float splitMinHz = 50.0f, splitMaxHz = 1000.0f, splitDefaultHz = 150.0f;
    // Band level handles: the plot's top is +12 dB, its bottom the parameter's minimum (-inf).
    static float bandDbAt(float y, float plotHeight) noexcept;
    static float bandYAt(float db, float plotHeight) noexcept;
    static juce::String formatBandDb(float db);

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override { sonar.updateRunning(); }

    const juce::String& getTunerDetail() const noexcept { return tunerDetail; }
    int getLitString() const noexcept { return litString; }

    // ---- N3: the window's tuner panel (big note, cents scale, Hz) ----
    // The tuner's Mute key and A4 reference are the window's own controls: the only BoundControls outside the pages.
    BoundControl& getTunerMute() noexcept { return tunerMute; }
    BoundControl& getTunerReference() noexcept { return tunerReference; }
    // The Phase chip beside the sum readout: auto-align's state; a click re-aligns (disabled with no capture).
    juce::TextButton& getPhaseChip() noexcept { return phaseChip; }
    double getTunerCents() const noexcept { return tunerCents; }
    bool hasTunerNote() const noexcept { return tunerHasNote; }
    // Where the big note, its octave and the cents/flat-sharp text go, sized from the note's measured width so a sharp
    // ("D#") is never clipped and the octave follows it instead of covering its second glyph.
    TunerNoteLayout getTunerNoteLayout(const juce::String& note) const;
    static constexpr float tunerNoteHeight = 64.0f, tunerOctaveHeight = 16.0f, tunerCentsHeight = 30.0f;
    // The cents reading's unit: small text after the number ("-3 cents"), lower case like the other units.
    static constexpr float tunerCentsUnitHeight = 13.0f;
    static constexpr int tunerCentsUnitGap = 5;
    static constexpr const char* tunerCentsUnit = "cents";

private:
    void updateFromParameters();
    void layoutHandles();
    void syncListenButtons();
    void showPhaseChip(const UmbrielProcessor::AlignChipInfo& chip);

    UiModel& model;
    SonarView sonar;
    ParameterHandle splitHandle, cleanHandle, ampHandle;
    ListenButton soloClean, soloAmp, xray;
    ListenLatch latch;
    juce::Label sumCaption, sumLabel;
    BoundControl tunerMute, tunerReference;
    juce::TextButton phaseChip { "Phase" };

    juce::String tunerText { "--" }, tunerDetail, contextText;
    juce::String tunerNote, tunerOctave, tunerHz;
    double tunerCents = 0.0;
    bool tunerHasNote = false;
    juce::Rectangle<int> tunerArea, centsArea;
    int litString = -1;
    SumHealth health;
    engine::autoalign::Table lastTable;
    UmbrielProcessor::AlignChipInfo lastChip;
    bool haveHealthInputs = false;
    std::vector<float> healthCurve;
    juce::Rectangle<int> headerArea, readoutArea, axisArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HeroDisplay)
};
} // namespace umbriel::ui
