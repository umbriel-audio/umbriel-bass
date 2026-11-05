// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "MainPanel.h"

#include <tuple>

namespace umbriel::ui
{
namespace
{
using Shape = BoundControl::Shape;
namespace pid = umbriel::params;
constexpr int margin = 12, drawerHeight = layout::titleHeight + layout::cellHeight + layout::padding;

// N13: the Phase chip shows auto-align's state: text, colour and tooltip per state; disabled with no capture.
void showPhaseChip(juce::TextButton& chip, const UiModel& model)
{
    using Chip = UmbrielProcessor::AlignChip;
    const auto info = model.getPhaseChip();
    const auto token = info.chip == Chip::locked ? Token::accentStrong
                       : info.chip == Chip::ok   ? Token::accent
                       : info.chip == Chip::check ? Token::warning
                                                  : Token::inkMuted;
    const auto colour = tokenColour(chip, token);
    if (chip.getButtonText() == info.text && chip.getTooltip() == info.detail
        && chip.findColour(juce::TextButton::textColourOffId) == colour && chip.isEnabled() == (info.chip != Chip::off))
        return;
    chip.setButtonText(info.text);
    chip.setTooltip(info.detail);
    chip.setColour(juce::TextButton::textColourOffId, colour);
    chip.setEnabled(info.chip != Chip::off);
}
} // namespace

// ---- MainPanel -----------------------------------------------------------------------------------------------
MainPanel::MainPanel(UiModel& m) : model(m), loader(m)
{
    inputMeter.setTitle("Input level");
    outputMeter.setTitle("Output level");
    grMeter.setTitle("Comp gain reduction");
    // Input: trim + meter, Calibrate (N14b: opens the Calibrate dialog through the UiModel).
    inputModule.setColumns(2);
    add(inputModule, pid::input, "Trim");
    inputMeterCell.addAndMakeVisible(inputMeter);
    inputMeterCell.layout = [this](juce::Rectangle<int> r) { inputMeter.setBounds(r.withSizeKeepingCentre(14, r.getHeight() - 12)); };
    inputModule.addCell(inputMeterCell);
    calibrateButton.setTitle("Calibrate");
    calibrateButton.onClick = [this] { model.requestCalibration(); };
    calibrateCell.addAndMakeVisible(calibrateButton);
    calibrateCell.layout = [this](juce::Rectangle<int> r) { calibrateButton.setBounds(r.withSizeKeepingCentre(r.getWidth() - 12, 28)); };
    inputModule.addCell(calibrateCell, 2);

    // Output: level + meter with limiter / gate / NaN lamps, gate on, mute, Safe DI, True DI.
    add(outputModule, pid::output, "Output");
    outputMeterCell.addAndMakeVisible(outputMeter);
    outputMeterCell.addAndMakeVisible(limiterLamp);
    outputMeterCell.addAndMakeVisible(gateLamp);
    outputMeterCell.addAndMakeVisible(nanLamp);
    outputMeterCell.layout = [this](juce::Rectangle<int> r)
    {
        r = r.reduced(4);
        outputMeter.setBounds(r.removeFromLeft(12));
        r.removeFromLeft(6);
        const int third = r.getHeight() / 3;
        for (auto* lamp : { &limiterLamp, &gateLamp, &nanLamp })
            lamp->setBounds(r.removeFromTop(third).withSizeKeepingCentre(r.getWidth(), 18));
    };
    outputModule.addCell(outputMeterCell);
    add(outputModule, pid::gateOn, "Gate");
    add(outputModule, pid::outputMute, "Mute");
    add(outputModule, pid::safeDi, "Safe DI");
    add(outputModule, ids::trueDi, "True DI", Shape::toggle);

    // Comp: On, Amount, Style, Mix, Low Guard, GR meter.
    add(compModule, pid::compOn, "Comp");
    add(compModule, pid::compAmount, "Amount");
    add(compModule, pid::compStyle, "Style");
    add(compModule, pid::compMix, "Mix");
    add(compModule, pid::compLowGuard, "Low Guard");
    grLabel.setJustificationType(juce::Justification::centred);
    grLabel.setFont(juce::FontOptions(12.0f));
    grLabel.setText("GR 0.0 dB", juce::dontSendNotification);
    compGrCell.addAndMakeVisible(grLabel);
    compGrCell.addAndMakeVisible(grMeter);
    compGrCell.layout = [this](juce::Rectangle<int> r)
    {
        r = r.reduced(4);
        grLabel.setBounds(r.removeFromTop(18));
        grMeter.setBounds(r.withSizeKeepingCentre(r.getWidth(), 10));
    };
    compModule.addCell(compGrCell);

    // Split: Mode, Split, Blend, Drive, Low Glue and the Phase chip (N13: auto-align's state; a click re-aligns).
    add(splitModule, ids::mode, "Mode", Shape::choice);
    add(splitModule, ids::splitFreq, "Split");
    add(splitModule, ids::blend, "Blend");
    add(splitModule, ids::drive, "Drive");
    add(splitModule, ids::lowGlue, "Low Glue");
    phaseChip.setEnabled(false);
    phaseChip.setTooltip("Phase alignment: load a capture");
    phaseChip.onClick = [this]
    {
        model.realign();
        refresh(true);
    };
    phaseCell.addAndMakeVisible(phaseChip);
    phaseCell.layout = [this](juce::Rectangle<int> r) { phaseChip.setBounds(r.withSizeKeepingCentre(r.getWidth() - 12, 28)); };
    splitModule.addCell(phaseCell);

    // Amp: capture slot, cab slot + IR on/off.
    ampModule.addCell(captureSlot, 4);
    captureSlot.enableTone3000(model, UiModel::Slot::model); // N22: the TONE3000 entry and loaded-tone info
    ampModule.addCell(cabSlot, 3);
    add(ampModule, pid::irEnabled, "Cab IR");
    for (auto slot : { UiModel::Slot::model, UiModel::Slot::ir })
    {
        auto& view = getSlotView(slot);
        view.getLoadButton().onClick = [this, slot] { loader.choose(slot, [this] { refresh(true); }); };
        view.getClearButton().onClick = [this, slot]
        {
            model.clear(slot);
            refresh(true);
        };
        view.getActionButton().onClick = [this, slot] { runSlotAction(slot); };
    }

    // EQ: Bass, Low-mid + freq, High-mid + freq, Treble (and on/off).
    add(eqModule, pid::eqOn, "EQ");
    add(eqModule, pid::eqBass, "Bass");
    add(eqModule, pid::eqLowMid, "Low-mid");
    add(eqModule, pid::eqLowMidFreq, "LM freq");
    add(eqModule, pid::eqHighMid, "High-mid");
    add(eqModule, pid::eqHighMidFreq, "HM freq");
    add(eqModule, pid::eqTreble, "Treble");

    // N33W: Env filter (16 §5.1: On, Sound, then the knobs) and Extras: Translate, the Phone preview toggle (a runtime
    // monitoring toggle, not a parameter: never saved, and it changes the output while on) and "audible on phone".
    add(envModule, ids::envOn, "Env filter", Shape::toggle);
    add(envModule, ids::envSound, "Sound", Shape::choice);
    add(envModule, ids::envSweep, "Sweep");
    add(envModule, ids::envCutoff, "Cutoff");
    add(envModule, ids::envResonance, "Resonance");
    add(envModule, ids::envMix, "Mix");
    add(extrasModule, ids::translateAmount, "Translate");
    phoneToggle.setTitle("Phone preview");
    phoneToggle.setDescription("Simulates a phone speaker on the output while on. A monitoring aid: it changes what "
                               "the host records too, so turn it off before rendering. Never saved.");
    phoneToggle.setTooltip("Phone preview: hear the output through a phone-speaker simulation. It affects the output "
                           "while on (turn it off before rendering) and is never saved.");
    phoneToggle.setWantsKeyboardFocus(true);
    phoneToggle.onClick = [this]
    {
        model.setPhonePreview(phoneToggle.getToggleState());
        showPhoneWarning();
    };
    // Visible on the panel, not only in the tooltip (the plugin editor shows no tooltips): it affects the output, and
    // while on it says so in the warning colour.
    phoneWarning.setJustificationType(juce::Justification::centred);
    phoneWarning.setFont(juce::FontOptions(12.0f));
    phoneWarning.setMinimumHorizontalScale(1.0f);
    phoneCell.addAndMakeVisible(phoneToggle);
    phoneCell.addAndMakeVisible(phoneWarning);
    phoneCell.layout = [this](juce::Rectangle<int> r)
    {
        r = r.reduced(4);
        phoneToggle.setBounds(r.removeFromTop(28));
        phoneWarning.setBounds(r.removeFromTop(36));
    };
    extrasModule.addCell(phoneCell, 2);
    showPhoneWarning();
    phoneMeter.setTitle("Audible on phone");
    phoneLabel.setJustificationType(juce::Justification::centred);
    phoneLabel.setFont(juce::FontOptions(12.0f));
    phoneLabel.setText("On phone --", juce::dontSendNotification);
    phoneMeterCell.addAndMakeVisible(phoneLabel);
    phoneMeterCell.addAndMakeVisible(phoneMeter);
    phoneMeterCell.layout = [this](juce::Rectangle<int> r)
    {
        r = r.reduced(4);
        phoneLabel.setBounds(r.removeFromTop(18));
        phoneMeter.setBounds(r.withSizeKeepingCentre(r.getWidth(), 10));
    };
    extrasModule.addCell(phoneMeterCell);

    // Advanced drawers, one open at a time.
    addDrawer(inputModule, "Advanced", "Input advanced", { { pid::subHpf, "Sub HPF", Shape::choice } });
    addDrawer(compModule, "Advanced", "Comp advanced",
              { { pid::compLowGuardHz, "Guard freq", Shape::knob },
                { pid::compRatio, "Ratio", Shape::knob },
                { pid::compKnee, "Knee", Shape::knob },
                { pid::compAttack, "Attack", Shape::knob },
                { pid::compRelease, "Release", Shape::knob },
                { pid::compAutoRelease, "Auto release", Shape::toggle },
                { pid::compScListen, "SC listen", Shape::toggle },
                { pid::compAutoGain, "Auto gain", Shape::toggle },
                { pid::compOutput, "Output", Shape::knob } });
    addDrawer(splitModule, "Advanced", "Split advanced",
              { { ids::splitSlope, "Slope", Shape::choice },
                { ids::splitOverlap, "Overlap", Shape::knob },
                { ids::cleanLevel, "Clean level", Shape::knob },
                { ids::ampLevel, "Amp level", Shape::knob },
                { ids::grunt, "Grunt", Shape::knob },
                { ids::attack, "Attack", Shape::knob },
                { ids::cabPlacement, "Cab on", Shape::choice },
                { ids::fizzAuto, "Fizz auto", Shape::toggle },
                { ids::fizzFreq, "Fizz", Shape::knob },
                { ids::levelLock, "Level lock", Shape::toggle },
                { ids::cleanLpf, "Clean LPF", Shape::knob },
                { ids::ampHpf, "Amp HPF", Shape::knob },
                { ids::alignPolarity, "Polarity", Shape::choice },
                { ids::alignRotateAuto, "Rotate auto", Shape::toggle },
                { ids::alignRotate, "Rotate", Shape::knob },
                { ids::alignDelayAuto, "Delay auto", Shape::toggle },
                { ids::alignDelay, "Fine delay", Shape::knob } });
    // N13: grabbing Phase rotate or Fine delay (mouse or keys) while it's Auto first sets its parameter to the auto value
    // and turns it Manual, before the knob takes the value its gesture starts from, so nothing jumps.
    for (const auto& [id, control] : { std::pair { ids::alignRotate, UmbrielProcessor::AlignControl::rotate },
                                       std::pair { ids::alignDelay, UmbrielProcessor::AlignControl::delay } })
        if (auto* bound = findControl(id); bound != nullptr && bound->isBound())
            bound->onKnobPress = [this, bound, which = control]
            {
                model.touchAlignControl(which);
                const auto* parameter = bound->getParameter();
                bound->getSlider().setValue(parameter->convertFrom0to1(parameter->getValue()), juce::dontSendNotification);
            };
    addDrawer(ampModule, "Advanced", "Amp advanced", { { pid::normalize, "Level match", Shape::toggle } });
    addDrawer(eqModule, "Advanced", "EQ advanced",
              { { pid::eqBassFreq, "Bass freq", Shape::choice },
                { pid::eqLowMidQ, "LM Q", Shape::knob },
                { pid::eqHighMidQ, "HM Q", Shape::knob } });
    addDrawer(outputModule, "Gate", "Gate advanced",
              { { pid::gateThreshold, "Threshold", Shape::knob },
                { pid::gateHysteresis, "Hysteresis", Shape::knob },
                { pid::gateRelease, "Release", Shape::knob },
                { pid::gateRange, "Range", Shape::knob } });
    addDrawer(outputModule, "Advanced", "Output advanced",
              { { pid::limiterOn, "Limiter", Shape::toggle },
                { pid::tunerMute, "Tuner mute", Shape::toggle },
                { pid::tunerReference, "Tuner A4", Shape::knob } });
    // N33W: the envelope filter's advanced controls (16 §5.2) and Translate's.
    addDrawer(envModule, "Advanced", "Env filter advanced",
              { { pid::envVoice, "Voicing", Shape::choice },
                { pid::envPoles, "Slope", Shape::choice },
                { pid::envResponse, "Envelope", Shape::choice },
                { pid::envAttack, "Attack", Shape::knob },
                { pid::envRelease, "Release", Shape::knob },
                { pid::envDirection, "Direction", Shape::choice },
                { pid::envSensitivity, "Sensitivity", Shape::knob },
                { pid::envCurve, "Curve", Shape::choice },
                { pid::envDetector, "Detector", Shape::choice },
                { pid::envDetectorHpf, "Det. low cut", Shape::knob },
                { pid::envSaturation, "Saturation", Shape::knob },
                { pid::envBassKeep, "Bass keep", Shape::knob },
                { pid::envOutput, "Output", Shape::knob } });
    addDrawer(extrasModule, "Advanced", "Translate advanced",
              { { pid::translateRange, "Range", Shape::knob },
                { pid::translateCharacter, "Character", Shape::knob } });

    // Style only picks the detector law; this writes the style's settings into the advanced Comp controls.
    styleDefaults.setTooltip("Set ratio, knee, attack and release to the selected Style's defaults");
    styleDefaults.onClick = [this] { model.applyCompStyleDefaults(); };
    for (auto& drawer : drawers)
        if (drawer->panel->getTitleText() == "Comp advanced")
            drawer->panel->addHeaderButton(styleDefaults);

    // Tab order follows the signal: Input, Comp, Split, Amp, EQ, Output, then (N33W) Env filter and Extras, then the
    // open drawer.
    int order = 0;
    for (auto* module : { &inputModule, &compModule, &splitModule, &ampModule, &eqModule, &outputModule, &envModule,
                          &extrasModule })
    {
        module->setExplicitFocusOrder(++order);
        addAndMakeVisible(*module);
    }
    for (auto& drawer : drawers)
        drawer->panel->setExplicitFocusOrder(++order);
    addAndMakeVisible(hero);

    setSize(preferredWidth, preferredHeight);
    refresh(true);
}

MainPanel::~MainPanel() = default;

void MainPanel::runSlotAction(UiModel::Slot slot)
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
    refresh(true);
}

BoundControl& MainPanel::add(ModulePanel& module, const char* id, const juce::String& label, Shape placeholderShape)
{
    controls.push_back(std::make_unique<BoundControl>(model, id, label, placeholderShape));
    module.addCell(*controls.back());
    return *controls.back();
}

MainPanel::Drawer& MainPanel::addDrawer(ModulePanel& owner, const juce::String& buttonText, const juce::String& title,
                                        std::initializer_list<std::tuple<const char*, const char*, Shape>> items)
{
    auto drawer = std::make_unique<Drawer>();
    drawer->buttonText = buttonText;
    drawer->panel = std::make_unique<ModulePanel>(title, (int) items.size());
    for (const auto& [id, label, shape] : items)
    {
        drawer->ids.add(id);
        add(*drawer->panel, id, label, shape);
    }
    drawer->button = std::make_unique<juce::TextButton>(buttonText);
    drawer->button->setClickingTogglesState(false);
    drawer->button->setTooltip(title);
    const int index = (int) drawers.size();
    drawer->button->onClick = [this, index] { toggleDrawer(index); };
    owner.addHeaderButton(*drawer->button);
    addChildComponent(*drawer->panel);
    drawers.push_back(std::move(drawer));
    return *drawers.back();
}

void MainPanel::toggleDrawer(int index)
{
    openDrawer = openDrawer == index ? -1 : index;
    for (int i = 0; i < (int) drawers.size(); ++i)
    {
        drawers[(size_t) i]->panel->setVisible(i == openDrawer);
        drawers[(size_t) i]->button->setToggleState(i == openDrawer, juce::dontSendNotification);
    }
    repaint();
}

juce::String MainPanel::getDrawerTitle(int index) const
{
    return juce::isPositiveAndBelow(index, (int) drawers.size()) ? drawers[(size_t) index]->panel->getTitleText()
                                                                   : juce::String();
}

std::vector<BoundControl*> MainPanel::getControls() const
{
    std::vector<BoundControl*> result;
    for (const auto& control : controls)
        result.push_back(control.get());
    return result;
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

BoundControl* MainPanel::findControl(const juce::String& id) const
{
    for (const auto& control : controls)
        if (control->getParameterId() == id)
            return control.get();
    return nullptr;
}

// N33W: the Phone preview's visible caption: always says it affects the output; while on, in the warning colour.
void MainPanel::showPhoneWarning()
{
    const bool on = model.getPhonePreview();
    const juce::String text = on ? "ON: changes the output and renders" : "Affects the output while on";
    if (phoneWarning.getText() != text)
        phoneWarning.setText(text, juce::dontSendNotification);
    phoneWarning.setColour(juce::Label::textColourId, tokenColour(*this, on ? Token::warning : Token::inkMuted));
}

void MainPanel::refresh(bool slow)
{
    const auto& r = model.getReadings();
    inputMeter.setLevel(MeterBar::fromDb(r.inputDb));
    outputMeter.setLevel(MeterBar::fromDb(r.outputDb));
    grMeter.setLevel(std::abs(r.compGainReductionDb) / 20.0f);
    grLabel.setText("GR " + juce::String(std::abs(r.compGainReductionDb), 1) + " dB", juce::dontSendNotification);
    limiterLamp.setOn(std::abs(r.limiterReductionDb) > 0.05f);
    gateLamp.setOn(r.gateOpen);
    nanLamp.setOn(r.nanFlag);
    nanLamp.setCaption(r.nanFlag ? "NaN: capture reset" : "NaN guard");
    hero.refresh(slow); // N19: tuner, Split line and band handles, Listen; sum health on slow ticks

    if (!slow)
        return;
    // N33W: "audible on phone" and the toggle (another editor, or a restore, may have changed it).
    const float audible = model.getPhoneAudibility();
    phoneMeter.setLevel(audible);
    phoneLabel.setText("On phone " + juce::String(juce::roundToInt(100.0f * audible)) + "%", juce::dontSendNotification);
    if (phoneToggle.getToggleState() != model.getPhonePreview())
        phoneToggle.setToggleState(model.getPhonePreview(), juce::dontSendNotification);
    showPhoneWarning();
    showPhaseChip(phaseChip, model);
    showAutoAlignValues();
    captureSlot.update(model.getSlotInfo(UiModel::Slot::model));
    cabSlot.update(model.getSlotInfo(UiModel::Slot::ir));
    for (auto& drawer : drawers)
        drawer->button->setButtonText(drawerButtonText(model, drawer->buttonText, drawer->ids));

    // N14b: the gentle "Calibrate" hint while uncalibrated.
    const bool calibrated = model.isCalibrated();
    calibrateButton.setTooltip(calibrated ? "Calibrated for " + model.getActiveProfileName() + ". Calibrate again or another bass."
                                          : "Not calibrated: Comp and Drive assume a loudest note of -12 dBFS. Calibrate takes under a minute.");
    calibrateButton.setColour(juce::TextButton::textColourOffId,
                              tokenColour(*this, calibrated ? Token::ink : Token::accentStrong));
}

void MainPanel::paint(juce::Graphics& g)
{
    if (openDrawer < 0)
    {
        g.setColour(tokenColour(*this, Token::inkMuted));
        g.setFont(juce::FontOptions(13.0f));
        g.drawText("Advanced: open a module's drawer from its title bar. A dot means a setting in it is changed.",
                   getLocalBounds().reduced(margin).removeFromBottom(drawerHeight), juce::Justification::centred);
    }
}

void MainPanel::resized()
{
    auto area = getLocalBounds().reduced(margin);
    const int rowHeight = compModule.preferredHeight();

    auto rowA = area.removeFromTop(rowHeight);
    inputModule.setBounds(rowA.removeFromLeft(inputModule.preferredWidth()));
    rowA.removeFromLeft(layout::gap);
    outputModule.setBounds(rowA.removeFromRight(outputModule.preferredWidth()));
    rowA.removeFromRight(layout::gap);
    hero.setBounds(rowA);

    area.removeFromTop(layout::gap);
    auto rowB = area.removeFromTop(rowHeight);
    for (auto* module : { &compModule, &splitModule, &ampModule, &eqModule })
    {
        module->setBounds(rowB.removeFromLeft(module->preferredWidth()));
        rowB.removeFromLeft(layout::gap);
    }

    // N33W: Env filter and Extras.
    area.removeFromTop(layout::gap);
    auto rowC = area.removeFromTop(envModule.preferredHeight());
    envModule.setBounds(rowC.removeFromLeft(envModule.preferredWidth()));
    rowC.removeFromLeft(layout::gap);
    extrasModule.setBounds(rowC.removeFromLeft(extrasModule.preferredWidth()));

    area.removeFromTop(layout::gap);
    const auto drawerArea = area.removeFromTop(drawerHeight);
    for (auto& drawer : drawers)
        drawer->panel->setBounds(drawerArea.withWidth(juce::jmin(drawerArea.getWidth(),
                                                                 drawer->panel->preferredWidth() + 120)));
}
} // namespace umbriel::ui
