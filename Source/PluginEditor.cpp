// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginEditor.h"

namespace
{
const juce::Colour background { 0xff1b1d22 };
const juce::Colour panel { 0xff262931 };
const juce::Colour accent { 0xffe0a040 };

constexpr int cellWidth = 82, cellHeight = 78, groupHeader = 22, groupPadding = 8, gap = 10;

int groupWidth(int columns)
{
    return columns * cellWidth + 2 * groupPadding;
}

int groupHeight(int rows)
{
    return groupHeader + rows * cellHeight + groupPadding;
}

juce::String formatDb(float db)
{
    return db <= engine::Engine::meterFloorDb + 1.0f ? juce::String("-inf") : juce::String(db, 1);
}
} // namespace

UmbrielEditor::ParamControl::ParamControl(juce::AudioProcessorValueTreeState& state, const umbriel::params::Spec& spec,
                                          const juce::String& shortName)
{
    using umbriel::params::Kind;
    label.setText(shortName, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    label.setMinimumHorizontalScale(0.6f);
    label.setTooltip(spec.name);
    addAndMakeVisible(label);

    switch (spec.kind)
    {
        case Kind::floating:
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, cellWidth - 8, 18);
            if (juce::String(spec.unit).isNotEmpty())
                slider.setTextValueSuffix(juce::String(" ") + spec.unit);
            slider.setColour(juce::Slider::rotarySliderFillColourId, accent);
            slider.setColour(juce::Slider::thumbColourId, accent);
            sliderAttachment = std::make_unique<SliderAttachment>(state, spec.id, slider);
            addAndMakeVisible(slider);
            break;
        case Kind::boolean:
            isToggle = true;
            toggle.setButtonText("On");
            buttonAttachment = std::make_unique<ButtonAttachment>(state, spec.id, toggle);
            addAndMakeVisible(toggle);
            break;
        case Kind::choice:
            isCombo = true;
            combo.addItemList(umbriel::params::choiceNames(spec), 1);
            comboAttachment = std::make_unique<ComboBoxAttachment>(state, spec.id, combo);
            addAndMakeVisible(combo);
            break;
    }
}

void UmbrielEditor::ParamControl::resized()
{
    auto area = getLocalBounds().reduced(2);
    label.setBounds(area.removeFromTop(16));
    if (isToggle)
        toggle.setBounds(area.withSizeKeepingCentre(60, 24));
    else if (isCombo)
        combo.setBounds(area.withSizeKeepingCentre(area.getWidth(), 24));
    else
        slider.setBounds(area);
}

UmbrielEditor::UmbrielEditor(UmbrielProcessor& p)
    : AudioProcessorEditor(p),
      processor(p),
      inputAttachment(p.parameters, "input", inputSlider),
      outputAttachment(p.parameters, "output", outputSlider),
      normalizeAttachment(p.parameters, "normalize", normalizeToggle),
      irAttachment(p.parameters, "irEnabled", irToggle)
{
    namespace ids = umbriel::params;

    setUpFileRow(modelRow, Slot::model, "Load Model...", "*.nam");
    setUpFileRow(irRow, Slot::ir, "Load IR...", "*.wav");

    setUpKnob(inputSlider, inputLabel, "Input");
    setUpKnob(outputSlider, outputLabel, "Output");

    addAndMakeVisible(normalizeToggle);
    addAndMakeVisible(irToggle);

    qualityBox.addItemList({ "Full", "Lite" }, 1);
    qualityAttachment = std::make_unique<ComboBoxAttachment>(p.parameters, "quality", qualityBox);
    addAndMakeVisible(qualityBox);
    qualityLabel.setText("A2 size", juce::dontSendNotification);
    qualityLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(qualityLabel);

    compGroup = &addGroup("Comp (Pre)", 7,
                          { { ids::compOn, "Comp" }, { ids::compAmount, "Amount" }, { ids::compStyle, "Style" },
                            { ids::compMix, "Mix" }, { ids::compLowGuard, "Low Guard" },
                            { ids::compLowGuardHz, "Guard Hz" }, { ids::compOutput, "Output" },
                            { ids::compRatio, "Ratio (21=inf)" }, { ids::compKnee, "Knee" },
                            { ids::compAttack, "Attack" }, { ids::compRelease, "Release" },
                            { ids::compAutoRelease, "Auto Rel" }, { ids::compAutoGain, "Auto Gain" },
                            { ids::compScListen, "SC Listen" } });
    addGroup("Bass EQ", 5,
             { { ids::eqOn, "EQ" }, { ids::eqBass, "Bass" }, { ids::eqLowMid, "Low-Mid" }, { ids::eqHighMid, "High-Mid" },
               { ids::eqTreble, "Treble" }, { ids::eqBassFreq, "Bass Hz" }, { ids::eqLowMidFreq, "LM Hz" },
               { ids::eqLowMidQ, "LM Q" }, { ids::eqHighMidFreq, "HM Hz" }, { ids::eqHighMidQ, "HM Q" } });
    addGroup("Input", 2, { { ids::subHpf, "Sub HPF" }, { ids::safeDi, "Safe DI" } });
    addGroup("Gate", 5,
             { { ids::gateOn, "Gate" }, { ids::gateThreshold, "Threshold" }, { ids::gateHysteresis, "Hysteresis" },
               { ids::gateRelease, "Release" }, { ids::gateRange, "Range" } });
    addGroup("Output", 2, { { ids::limiterOn, "Limiter" }, { ids::outputMute, "Mute" } });
    addGroup("Tuner", 2, { { ids::tunerMute, "Mute" }, { ids::tunerReference, "A4" } });

    // Style only picks the detector law; this writes the style's ratio, knee, attack, release and auto release
    // into the advanced controls (user action only, so restoring a session never overwrites them).
    styleDefaultsButton.onClick = [this] { applyStyleDefaults(); };
    addAndMakeVisible(styleDefaultsButton);

    for (auto* readout : { &meterReadout, &tunerReadout })
    {
        readout->setJustificationType(juce::Justification::centredLeft);
        readout->setFont(juce::FontOptions(15.0f));
        addAndMakeVisible(*readout);
    }

    setSize(groupWidth(7) + groupWidth(5) + gap + 24, 30 + 120 + groupHeight(2) + groupHeight(1) + 60 + 4 * gap + 24);
    timerCallback();
    startTimerHz(15);
}

UmbrielEditor::~UmbrielEditor()
{
    stopTimer();
}

UmbrielEditor::Group& UmbrielEditor::addGroup(const juce::String& title, int columns,
                                              std::initializer_list<std::pair<const char*, const char*>> idsAndShortNames)
{
    auto group = std::make_unique<Group>();
    group->title = title;
    group->columns = columns;
    for (const auto& [id, shortName] : idsAndShortNames)
    {
        const auto* spec = umbriel::params::find(id);
        jassert(spec != nullptr);
        if (spec == nullptr)
            continue;
        group->controls.push_back(std::make_unique<ParamControl>(processor.parameters, *spec, shortName));
        addAndMakeVisible(*group->controls.back());
    }
    groups.push_back(std::move(group));
    return *groups.back();
}

void UmbrielEditor::applyStyleDefaults()
{
    namespace ids = umbriel::params;
    using umbriel::dsp::comp::Character;
    const int style = juce::roundToInt(processor.parameters.getRawParameterValue(ids::compStyle)->load());
    const auto s = umbriel::dsp::comp::styleDefaults(style == 1 ? Character::punch
                                                     : style == 2 ? Character::clean
                                                                  : Character::smooth);
    const auto set = [this](const char* id, double physical)
    {
        if (auto* parameter = processor.parameters.getParameter(id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1((float) physical));
    };
    set(ids::compRatio, s.ratio);
    set(ids::compKnee, s.kneeDb);
    set(ids::compAttack, s.attackMs);
    set(ids::compRelease, s.releaseMs);
    set(ids::compAutoRelease, s.autoRelease ? 1.0 : 0.0);
}

void UmbrielEditor::setUpFileRow(FileRow& row, Slot slot, const juce::String& buttonText,
                                   const juce::String& patterns)
{
    row.load.setButtonText(buttonText);
    row.load.onClick = [this, slot, patterns] { chooseFile(slot, patterns); };
    row.clear.onClick = [this, slot] { processor.clear(slot); timerCallback(); };
    row.info.setJustificationType(juce::Justification::centredLeft);
    row.info.setMinimumHorizontalScale(0.7f);

    addAndMakeVisible(row.load);
    addAndMakeVisible(row.clear);
    addAndMakeVisible(row.info);
}

void UmbrielEditor::setUpKnob(juce::Slider& slider, juce::Label& label, const juce::String& text)
{
    slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 20);
    slider.setTextValueSuffix(" dB");
    slider.setColour(juce::Slider::rotarySliderFillColourId, accent);
    slider.setColour(juce::Slider::thumbColourId, accent);
    addAndMakeVisible(slider);

    label.setText(text, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(label);
}

void UmbrielEditor::chooseFile(Slot slot, const juce::String& patterns)
{
    chooser = std::make_unique<juce::FileChooser>(slot == Slot::model ? "Choose a NAM model" : "Choose a cab IR",
                                                  juce::File(), patterns);

    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [this, slot](const juce::FileChooser& fc)
                         {
                             const auto file = fc.getResult();
                             if (file == juce::File())
                                 return;

                             const auto error = processor.loadFile(slot, file);
                             if (error.isNotEmpty())
                                 juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                        "Couldn't load file", error);
                             timerCallback();
                         });
}

void UmbrielEditor::timerCallback()
{
    const auto show = [](juce::Label& label, const juce::String& text, const juce::String& placeholder)
    {
        label.setText(text.isNotEmpty() ? text : placeholder, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, text.isNotEmpty() ? juce::Colours::white : juce::Colours::grey);
    };
    auto modelText = processor.getDescription(Slot::model);
    if (const auto qualityError = processor.getQualityError(); qualityError.isNotEmpty())
        modelText << "\n" << qualityError;
    show(modelRow.info, modelText, "No model loaded (DI path)");
    show(irRow.info, processor.getDescription(Slot::ir), "No IR loaded");

    // Full/Lite only means something for A2 (slimmable) models.
    qualityBox.setEnabled(processor.isModelSlimmable());

    // Peak-hold meters: take the peak since the last tick.
    auto& meters = processor.getMeters();
    const float in = meters.inputPeakDb.exchange(engine::Engine::meterFloorDb);
    const float out = meters.outputPeakDb.exchange(engine::Engine::meterFloorDb);
    const float gr = meters.compGainReductionDb.exchange(0.0f);
    const float lim = meters.limiterReductionDb.exchange(0.0f);

    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (const int trips = processor.getNanTripCount(); trips != lastNanTrips)
    {
        lastNanTrips = trips;
        nanFlagUntil = now + 3000.0;
    }
    const bool nanFlag = now < nanFlagUntil;

    juce::String text;
    text << "In " << formatDb(in) << " dBFS   Out " << formatDb(out) << " dBFS   Comp GR " << juce::String(gr, 1)
         << " dB   Limiter " << juce::String(lim, 1) << " dB   Gate " << (meters.gateOpen.load() ? "open" : "closed")
         << "   " << (nanFlag ? "NaN GUARD TRIPPED (model reset)" : "NaN guard ok");
    meterReadout.setText(text, juce::dontSendNotification);
    meterReadout.setColour(juce::Label::textColourId, nanFlag ? juce::Colours::orangered : juce::Colours::white);

    const auto reading = processor.getTunerReading();
    juce::String tuner = "Tuner: ";
    if (reading.hasNote)
        tuner << reading.noteName << reading.octave << "  " << (reading.cents >= 0.0 ? "+" : "")
              << juce::String(reading.cents, 1) << " c  (" << juce::String(reading.hz, 2) << " Hz)";
    else
        tuner << "--";
    tunerReadout.setText(tuner, juce::dontSendNotification);
}

void UmbrielEditor::paint(juce::Graphics& g)
{
    g.fillAll(background);

    auto area = getLocalBounds().reduced(12);
    g.setColour(accent);
    g.setFont(juce::FontOptions(22.0f).withStyle("Bold"));
    g.drawText("UMBRIEL BASS", area.removeFromTop(30), juce::Justification::centredLeft);

    g.setColour(panel);
    g.fillRoundedRectangle(area.removeFromTop(120).toFloat(), 6.0f);

    g.setFont(juce::FontOptions(14.0f).withStyle("Bold"));
    for (const auto& group : groups)
    {
        g.setColour(panel);
        g.fillRoundedRectangle(group->bounds.toFloat(), 6.0f);
        g.setColour(accent);
        g.drawText(group->title, group->bounds.reduced(groupPadding, 0).removeFromTop(groupHeader),
                   juce::Justification::centredLeft);
    }
}

void UmbrielEditor::layOut(Group& group, juce::Rectangle<int> area)
{
    group.bounds = area;
    auto inner = area.reduced(groupPadding, 0).withTrimmedTop(groupHeader);
    for (size_t i = 0; i < group.controls.size(); ++i)
    {
        const int column = (int) i % group.columns, row = (int) i / group.columns;
        group.controls[i]->setBounds(inner.getX() + column * cellWidth, inner.getY() + row * cellHeight, cellWidth,
                                     cellHeight);
    }
}

void UmbrielEditor::resized()
{
    auto area = getLocalBounds().reduced(12);
    area.removeFromTop(30);

    auto top = area.removeFromTop(120);
    auto files = top.removeFromLeft(560).reduced(10);
    for (auto* row : { &modelRow, &irRow })
    {
        auto line = files.removeFromTop(50);
        row->load.setBounds(line.removeFromLeft(110).withSizeKeepingCentre(110, 28));
        line.removeFromLeft(6);
        row->clear.setBounds(line.removeFromLeft(60).withSizeKeepingCentre(60, 28));
        line.removeFromLeft(10);
        row->info.setBounds(line);
    }

    auto knobs = top.reduced(0, 6);
    for (auto [slider, label] : { std::pair { &inputSlider, &inputLabel }, std::pair { &outputSlider, &outputLabel } })
    {
        auto column = knobs.removeFromLeft(100);
        label->setBounds(column.removeFromTop(18));
        slider->setBounds(column);
    }

    auto options = knobs.reduced(16, 4);
    normalizeToggle.setBounds(options.removeFromTop(28));
    irToggle.setBounds(options.removeFromTop(28));
    options.removeFromTop(6);
    auto qualityLine = options.removeFromTop(28);
    qualityLabel.setBounds(qualityLine.removeFromLeft(70));
    qualityBox.setBounds(qualityLine.removeFromLeft(110));

    area.removeFromTop(gap);
    // Row 1: Comp, EQ (two rows of controls each). Row 2: Input, Gate, Output, Tuner.
    auto rowOne = area.removeFromTop(groupHeight(2));
    area.removeFromTop(gap);
    auto rowTwo = area.removeFromTop(groupHeight(1));
    area.removeFromTop(gap);

    for (auto& group : groups)
    {
        const int rows = ((int) group->controls.size() + group->columns - 1) / group->columns;
        auto& row = rows > 1 ? rowOne : rowTwo;
        layOut(*group, row.removeFromLeft(groupWidth(group->columns)).withHeight(groupHeight(rows)));
        row.removeFromLeft(gap);
    }

    if (compGroup != nullptr)
        styleDefaultsButton.setBounds(compGroup->bounds.getRight() - groupPadding - 110, compGroup->bounds.getY() + 2,
                                      110, groupHeader - 4);

    meterReadout.setBounds(area.removeFromTop(26));
    tunerReadout.setBounds(area.removeFromTop(26));
}
