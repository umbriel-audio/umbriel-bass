// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "FirstRunWizard.h"

#include <cmath>

namespace umbriel::ui
{
namespace
{
using State = CalibrationFlow::State;
using umbriel::state::Pickups;
constexpr int cardWidth = 600, cardHeight = 400, pad = 20;
constexpr int pickupsGroup = 4243;
constexpr double peakHoldSeconds = 2.0;
constexpr float peakDecayDbPerTick = 0.4f; // ~12 dB/s at 30 Hz once the hold has run out

int& openCount()
{
    static int count = 0;
    return count;
}

bool& autoShowWithoutWrapper()
{
    static bool enabled = false;
    return enabled;
}

double nowSeconds()
{
    return juce::Time::getMillisecondCounterHiRes() * 0.001;
}
} // namespace

const char* FirstRunWizard::toString(Step s) noexcept
{
    switch (s)
    {
        case Step::welcome: return "welcome";
        case Step::trim: return "input trim";
        case Step::calibrate: return "calibrate";
        case Step::rig: return "starting rig";
        case Step::done: return "done";
    }
    return "";
}

FirstRunWizard::Decision FirstRunWizard::decide(const UiSettingsData& settings, bool hasProfile, bool anotherOpen) noexcept
{
    if (settings.isSetupDone())
        return Decision::none;
    if (hasProfile)
        return Decision::markDone;
    return anotherOpen ? Decision::none : Decision::show;
}

int FirstRunWizard::getOpenCount() noexcept
{
    return openCount();
}

bool FirstRunWizard::autoShowApplies(juce::AudioProcessor::WrapperType wrapper) noexcept
{
    return wrapper != juce::AudioProcessor::wrapperType_Undefined || autoShowWithoutWrapper();
}

void FirstRunWizard::setAutoShowWithoutWrapperForTesting(bool enabled) noexcept
{
    autoShowWithoutWrapper() = enabled;
}

FirstRunWizard::TrimAdvice FirstRunWizard::adviseTrim(float peakHoldDb) noexcept
{
    if (peakHoldDb < -60.0f)
        return TrimAdvice::noSignal;
    if (peakHoldDb < -15.0f)
        return TrimAdvice::tooQuiet;
    if (peakHoldDb <= -5.0f)
        return TrimAdvice::good;
    if (peakHoldDb < -1.0f)
        return TrimAdvice::hot;
    return TrimAdvice::clipping;
}

juce::String FirstRunWizard::adviceText(TrimAdvice advice)
{
    switch (advice)
    {
        case TrimAdvice::noSignal:
            return "No signal. Check that your bass is plugged in, its volume is up, and the right input is chosen.";
        case TrimAdvice::tooQuiet: return "A bit quiet: turn Input trim up until your loudest notes reach the green zone.";
        case TrimAdvice::good: return "Good: your loudest notes sit in the target zone.";
        case TrimAdvice::hot: return "A little hot: turn Input trim down a few dB.";
        case TrimAdvice::clipping:
            return "Clipping: turn Input trim down. If your interface's clip light comes on, lower its gain first.";
    }
    return {};
}

FirstRunWizard::FirstRunWizard(UiModel& m, CalibrationFlow::Timing timing, CalibrationFlow::Clock clock)
    : model(m), flow(m, timing, std::move(clock)), trim(m, umbriel::params::input, "Input trim")
{
    ++openCount();
    setTitle("Set up Umbriel Bass");
    setDescription("First-run setup: bass type, input trim, calibration and a starting rig");
    setWantsKeyboardFocus(true);
    setAlwaysOnTop(true);
    setFocusContainerType(FocusContainerType::keyboardFocusContainer); // Tab stays inside the setup

    initialTrim = model.getValue(umbriel::params::input);
    calibrationTrim = initialTrim;
    rigs = model.listRigs();
    for (const auto& r : rigs)
        if (r.id == "factory:di-starter")
            selectedRig = r.id;
    if (selectedRig.isEmpty() && !rigs.empty())
        selectedRig = rigs.front().id;

    title.setFont(juce::FontOptions(20.0f).withStyle("Bold"));
    stepLabel.setFont(juce::FontOptions(12.0f));
    countdown.setFont(juce::FontOptions(24.0f).withStyle("Bold"));
    countdown.setJustificationType(juce::Justification::centred);
    for (auto* label : { &body, &status, &rigDescription, &trimReadout })
    {
        label->setJustificationType(juce::Justification::topLeft);
        label->setMinimumHorizontalScale(1.0f);
    }
    for (auto* c : std::initializer_list<juce::Component*> { &stepLabel, &title, &body, &status })
        addAndMakeVisible(*c);
    for (auto* c : std::initializer_list<juce::Component*> { &countdown, &nameLabel, &trimReadout, &rigDescription,
                                                             &meter })
        addChildComponent(*c);

    // Step 1: bass type and name.
    for (auto* b : { &passive, &active })
    {
        b->setClickingTogglesState(true);
        b->setRadioGroupId(pickupsGroup);
        b->onClick = [this] { setPickups(getPickups()); };
        addChildComponent(*b);
    }
    passive.setTitle("Passive pickups");
    passive.setTooltip("Passive pickups (no battery)");
    active.setTitle("Active pickups");
    active.setTooltip("Active pickups (a preamp in the bass)");
    passive.setToggleState(true, juce::dontSendNotification);
    nameLabel.setText("Name this bass (optional):", juce::dontSendNotification);
    nameEditor.setTitle("Bass name");
    nameEditor.setDescription("Optional; \"My bass\" when left empty");
    nameEditor.setTextToShowWhenEmpty(CalibrationFlow::defaultName, juce::Colours::grey);
    nameEditor.setInputRestrictions(umbriel::state::BassProfile::maxNameLength);
    addChildComponent(nameEditor);

    // Step 2: input trim and meter.
    trim.setTooltip("Input trim: set it so your loudest notes peak around -12 to -6 dBFS");
    addChildComponent(trim);
    meter.setTitle("Input level");

    // Step 3: the calibration flow's buttons.
    calPrimary.setTitle("Calibration action");
    calSecondary.setTitle("Calibration secondary action");
    calPrimary.onClick = [this] { calPrimaryClicked(); };
    calSecondary.onClick = [this] { calSecondaryClicked(); };
    addChildComponent(calPrimary);
    addChildComponent(calSecondary);
    flow.onStateChanged = [this] { refresh(); };

    // Step 4: the starting rig.
    rigChooser.setTitle("Starting rig");
    for (size_t i = 0; i < rigs.size(); ++i)
        rigChooser.addItem(rigs[i].name, (int) i + 1);
    rigChooser.onChange = [this]
    {
        const int index = rigChooser.getSelectedItemIndex();
        if (index >= 0 && index < (int) rigs.size())
            setSelectedRig(rigs[(size_t) index].id);
    };
    addChildComponent(rigChooser);

    skipButton.setTitle("Skip setup");
    skipButton.setTooltip("Leave everything as it is; Settings > Set up Umbriel... runs this again");
    backButton.setTitle("Back");
    nextButton.setTitle("Next");
    skipButton.onClick = [this] { skipSetup(); };
    backButton.onClick = [this] { back(); };
    nextButton.onClick = [this] { next(); };
    for (auto* b : { &skipButton, &backButton, &nextButton })
        addAndMakeVisible(*b);

    // Tab order: the step's controls, then Next, Back, Skip setup.
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &passive, &active, &nameEditor, &trim, &calPrimary,
                                                             &calSecondary, &rigChooser, &nextButton, &backButton,
                                                             &skipButton })
        c->setExplicitFocusOrder(order++);

    refresh();
    startTimerHz(30);
}

FirstRunWizard::~FirstRunWizard()
{
    stopTimer();
    flow.onStateChanged = nullptr;
    if (!finished)
        --openCount();
}

Pickups FirstRunWizard::getPickups() const noexcept
{
    return active.getToggleState() ? Pickups::active : Pickups::passive;
}

void FirstRunWizard::setPickups(Pickups p)
{
    (p == Pickups::active ? active : passive).setToggleState(true, juce::dontSendNotification);
    // A calibration made with the other bass type is redone.
    if (flow.getState() == State::result && flow.getPickups() != p)
    {
        calibrationNote = "The bass type changed after calibrating, so the calibration was cleared: calibrate again.";
        flow.cancel();
    }
    refresh();
}

juce::String FirstRunWizard::getProfileName() const
{
    const auto trimmed = nameEditor.getText().trim();
    return trimmed.isNotEmpty() ? trimmed : juce::String(CalibrationFlow::defaultName);
}

void FirstRunWizard::setSelectedRig(const juce::String& id)
{
    for (const auto& r : rigs)
        if (r.id == id)
            selectedRig = id;
    refresh();
}

void FirstRunWizard::leaveCalibrateStep()
{
    // A recording or analysis in progress stops; a finished calibration is kept for Finish.
    const auto s = flow.getState();
    if (s != State::idle && s != State::result && s != State::error)
        flow.cancel();
}

void FirstRunWizard::goTo(Step s)
{
    if (finished)
        return;
    if (step == Step::calibrate && s != Step::calibrate)
        leaveCalibrateStep();
    checkCalibrationStillValid();
    step = s;
    finishError = {};
    refresh();
    resized(); // the meter moves between the trim and calibrate layouts
    if (auto* target = step == Step::welcome ? static_cast<juce::Component*>(&passive) : &nextButton;
        target->isShowing())
        target->grabKeyboardFocus();
}

void FirstRunWizard::back()
{
    if (step != Step::welcome)
        goTo((Step) ((int) step - 1));
}

void FirstRunWizard::next()
{
    if (step == Step::done)
        finish();
    else
        goTo((Step) ((int) step + 1));
}

bool FirstRunWizard::finish()
{
    if (finished)
        return true;
    checkCalibrationStillValid();
    // The rig first: it is the step that can fail for a reason the player can act on, and until it has loaded
    // nothing is committed. A rig that failed once is left out on the next Finish, so the player can still finish.
    if (selectedRig.isNotEmpty() && !rigLoaded && failedRig != selectedRig)
    {
        if (const auto error = model.loadRig(selectedRig); error.isNotEmpty())
        {
            failedRig = selectedRig;
            finishError = "Couldn't load \"" + getRigName(selectedRig) + "\": " + error.trimCharactersAtEnd(". ")
                        + ". Back to pick another rig, or Finish again to finish without one.";
            refresh();
            return false;
        }
        rigLoaded = true;
    }
    if (isCalibrated() && !profileSaved)
    {
        if (!flow.save(getProfileName()))
        {
            finishError = flow.getStatusText();
            refresh();
            return false;
        }
        profileSaved = true;
    }
    complete(true);
    return true;
}

juce::String FirstRunWizard::getRigName(const juce::String& id) const
{
    for (const auto& r : rigs)
        if (r.id == id)
            return r.name;
    return id;
}

void FirstRunWizard::checkCalibrationStillValid()
{
    // Calibration measures the bass after Input trim, so a trim change afterwards (the trim step, or the host) makes
    // the measurement wrong: it is redone. A recording in progress is stopped too. The note comes first: cancel()
    // refreshes the step that shows it.
    const auto s = flow.getState();
    if (s == State::idle || s == State::error || s == State::saved)
        return;
    if (std::abs(model.getValue(umbriel::params::input) - calibrationTrim) > 1.0e-3f)
    {
        calibrationNote = "Input trim changed after calibrating, so the calibration was cleared: calibrate again.";
        flow.cancel();
    }
}

void FirstRunWizard::startCalibration(bool retry)
{
    calibrationTrim = model.getValue(umbriel::params::input);
    calibrationNote = {};
    if (retry)
        flow.retry();
    else
        flow.begin(getPickups());
}

void FirstRunWizard::skipSetup()
{
    if (finished)
        return;
    flow.cancel();
    // Everything as it was: the trim back where it started (one gesture), nothing saved or loaded.
    if (std::abs(model.getValue(umbriel::params::input) - initialTrim) > 1.0e-4f)
        model.setValue(umbriel::params::input, initialTrim);
    complete(false);
}

void FirstRunWizard::complete(bool completed)
{
    finished = true;
    --openCount();
    stopTimer();
    setVisible(false);
    if (onFinished)
        onFinished(completed);
}

bool FirstRunWizard::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        skipSetup();
        return true;
    }
    return false;
}

void FirstRunWizard::tick()
{
    if (finished)
        return;
    flow.tick();
    checkCalibrationStillValid();
    // The trim meter: the editor polls the readings each tick; a held peak drives the guidance.
    const double now = nowSeconds();
    const float input = model.getReadings().inputDb;
    if (input >= peakHoldDb)
    {
        peakHoldDb = input;
        peakHeldAt = now;
    }
    else if (now - peakHeldAt > peakHoldSeconds)
    {
        peakHoldDb = juce::jmax(engine::Engine::meterFloorDb, peakHoldDb - peakDecayDbPerTick);
    }
    if (step == Step::trim || step == Step::calibrate)
        refresh();
}

void FirstRunWizard::calPrimaryClicked()
{
    switch (flow.getState())
    {
        case State::idle: startCalibration(false); break;
        case State::takePrompt: flow.recordTake(); break;
        case State::error:
        case State::result: startCalibration(true); break;
        default: break;
    }
    refresh();
}

void FirstRunWizard::calSecondaryClicked()
{
    switch (flow.getState())
    {
        case State::takePrompt:
        case State::recordingTake: flow.skipTake(); break;
        case State::countIn:
        case State::recordingLoudest:
        case State::analysingLoudest:
        case State::analysing: flow.cancel(); break;
        default: break;
    }
    refresh();
}

void FirstRunWizard::refresh()
{
    const auto ink = tokenColour(*this, Token::ink);
    const auto muted = tokenColour(*this, Token::inkMuted);
    stepLabel.setText("Set up Umbriel Bass - step " + juce::String(getStepNumber()) + " of " + juce::String(numSteps),
                      juce::dontSendNotification);
    stepLabel.setColour(juce::Label::textColourId, muted);
    title.setColour(juce::Label::textColourId, tokenColour(*this, Token::accentStrong));
    body.setColour(juce::Label::textColourId, ink);
    nameLabel.setColour(juce::Label::textColourId, ink);
    rigDescription.setColour(juce::Label::textColourId, muted);
    trimReadout.setColour(juce::Label::textColourId, ink);

    juce::String titleText, bodyText, statusText;
    const auto s = flow.getState();
    const bool counting = s == State::countIn || s == State::recordingLoudest || s == State::recordingTake;
    bool warn = false;
    switch (step)
    {
        case Step::welcome:
            titleText = "Let's get your bass ready";
            bodyText = "About a minute: your bass type, the input level, a quick calibration and a starting sound. "
                       "Which pickups does your bass have?";
            break;
        case Step::trim:
        {
            titleText = "Set your input trim first";
            bodyText = "Play your loudest notes and turn Input trim until they peak around -12 to -6 dBFS, "
                       "never clipping. Calibration measures your bass after this trim.";
            const auto advice = adviseTrim(peakHoldDb);
            statusText = adviceText(advice);
            warn = advice != TrimAdvice::good;
            trimReadout.setText(peakHoldDb > -60.0f ? "Peak " + UiModel::formatDb(peakHoldDb) : juce::String("Peak: none"),
                                juce::dontSendNotification);
            meter.setLevel(MeterBar::fromDb(peakHoldDb));
            break;
        }
        case Step::calibrate:
            titleText = "Calibrate your bass";
            if (s == State::idle)
                bodyText = "Press Start, then play your loudest note and let it ring. Then, if you like, play normally "
                           "for 10 seconds.";
            else if (s == State::result)
                bodyText = "Calibrated. It is saved as \"" + getProfileName() + "\" when you finish.";
            else
                bodyText = flow.getPrompt();
            statusText = flow.getStatusText();
            warn = s == State::error;
            if (s == State::idle && calibrationNote.isNotEmpty())
            {
                statusText = calibrationNote;
                warn = true;
            }
            countdown.setText(counting ? juce::String(flow.getSecondsLeft(), 1) + " s" : juce::String(),
                              juce::dontSendNotification);
            countdown.setColour(juce::Label::textColourId, tokenColour(*this, counting ? Token::accent : Token::inkMuted));
            meter.setLevel(MeterBar::fromDb(flow.getLevelDb()));
            break;
        case Step::rig:
        {
            titleText = "Pick a starting rig";
            bodyText = rigs.empty() ? juce::String("No rigs are available yet; you can pick one later in the header.")
                                    : juce::String("A starting sound to play through. You can change it any time.");
            for (size_t i = 0; i < rigs.size(); ++i)
                if (rigs[i].id == selectedRig)
                {
                    rigChooser.setSelectedId((int) i + 1, juce::dontSendNotification);
                    rigDescription.setText(rigs[i].description, juce::dontSendNotification);
                }
            break;
        }
        case Step::done:
        {
            titleText = "You're set";
            juce::String summary;
            if (isCalibrated() || profileSaved)
                summary << "Finish saves your bass as \"" << getProfileName() << "\". ";
            else if (calibrationNote.isNotEmpty())
                summary << "Not calibrated yet (" << calibrationNote.upToFirstOccurrenceOf(",", false, false)
                        << "): Comp and Drive assume a loudest note of -12 dBFS. ";
            else
                summary << "Not calibrated yet: Comp and Drive assume a loudest note of -12 dBFS. ";
            if (selectedRig.isNotEmpty() && failedRig == selectedRig && !rigLoaded)
                summary << "\"" << getRigName(selectedRig) << "\" couldn't load, so Finish keeps the current sound. ";
            else if (selectedRig.isNotEmpty())
                summary << "Finish loads \"" << getRigName(selectedRig) << "\". ";
            summary << "\n\nCalibrate again or add another bass from the Bass profile picker in the header. "
                       "Rigs are in the header too (< and >). Settings > Set up Umbriel... runs this again.";
            bodyText = summary;
            break;
        }
    }
    if (finishError.isNotEmpty())
    {
        statusText = finishError;
        warn = true;
    }

    title.setText(titleText, juce::dontSendNotification);
    body.setText(bodyText, juce::dontSendNotification);
    status.setText(statusText, juce::dontSendNotification);
    status.setColour(juce::Label::textColourId, tokenColour(*this, warn ? Token::warning : Token::inkMuted));

    passive.setVisible(step == Step::welcome);
    active.setVisible(step == Step::welcome);
    nameLabel.setVisible(step == Step::welcome);
    nameEditor.setVisible(step == Step::welcome);
    trim.setVisible(step == Step::trim);
    trimReadout.setVisible(step == Step::trim);
    meter.setVisible(step == Step::trim || (step == Step::calibrate && counting));
    countdown.setVisible(step == Step::calibrate && counting);
    rigChooser.setVisible(step == Step::rig && !rigs.empty());
    rigDescription.setVisible(step == Step::rig && !rigs.empty());

    juce::String primaryText, secondaryText;
    if (step == Step::calibrate)
    {
        switch (s)
        {
            case State::idle: primaryText = "Start"; break;
            case State::takePrompt: primaryText = "Record"; secondaryText = "Skip this part"; break;
            case State::recordingTake: secondaryText = "Skip this part"; break;
            case State::result: primaryText = "Calibrate again"; break;
            case State::error: primaryText = "Try again"; break;
            case State::countIn:
            case State::recordingLoudest:
            case State::analysingLoudest:
            case State::analysing: secondaryText = "Stop"; break;
            case State::saved: break;
        }
    }
    calPrimary.setButtonText(primaryText);
    calPrimary.setVisible(primaryText.isNotEmpty());
    calSecondary.setButtonText(secondaryText);
    calSecondary.setVisible(secondaryText.isNotEmpty());

    backButton.setEnabled(step != Step::welcome);
    nextButton.setButtonText(step == Step::done ? "Finish" : "Next");
    nextButton.setTitle(nextButton.getButtonText());
    repaint();
}

juce::Rectangle<int> FirstRunWizard::cardBounds() const
{
    return getLocalBounds().withSizeKeepingCentre(juce::jmin(cardWidth, getWidth() - 20),
                                                  juce::jmin(cardHeight, getHeight() - 20));
}

void FirstRunWizard::paint(juce::Graphics& g)
{
    g.fillAll(tokenColour(*this, Token::surfaceSunken).withAlpha(0.8f));
    const auto card = cardBounds().toFloat();
    g.setColour(tokenColour(*this, Token::surfaceRaised));
    g.fillRoundedRectangle(card, cornerRadius);
    g.setColour(tokenColour(*this, Token::outline));
    g.drawRoundedRectangle(card.reduced(0.5f), cornerRadius, 1.0f);
}

void FirstRunWizard::resized()
{
    auto area = cardBounds().reduced(pad);
    stepLabel.setBounds(area.removeFromTop(18));
    title.setBounds(area.removeFromTop(28));
    area.removeFromTop(6);
    body.setBounds(area.removeFromTop(58));

    auto buttons = area.removeFromBottom(30);
    skipButton.setBounds(buttons.removeFromLeft(100));
    nextButton.setBounds(buttons.removeFromRight(100));
    buttons.removeFromRight(8);
    backButton.setBounds(buttons.removeFromRight(90));
    area.removeFromBottom(8);
    status.setBounds(area.removeFromBottom(40));
    area.removeFromBottom(6);

    // Each step's controls share the middle area; only one step's set shows.
    auto middle = area;
    {
        auto row = middle.withHeight(30);
        passive.setBounds(row.removeFromLeft(110));
        row.removeFromLeft(8);
        active.setBounds(row.removeFromLeft(110));
        auto nameRow = middle.withTrimmedTop(46).withHeight(26);
        nameLabel.setBounds(nameRow.removeFromLeft(190));
        nameEditor.setBounds(nameRow.removeFromLeft(260));
    }
    {
        auto row = middle;
        trim.setBounds(row.removeFromLeft(110).withHeight(juce::jmin(row.getHeight(), 120)));
        row.removeFromLeft(12);
        trimReadout.setBounds(row.removeFromTop(22));
        meter.setBounds(row.removeFromTop(16));
    }
    {
        auto row = middle.withHeight(30);
        calPrimary.setBounds(row.removeFromLeft(140));
        row.removeFromLeft(8);
        calSecondary.setBounds(row.removeFromLeft(130));
        row.removeFromLeft(12);
        countdown.setBounds(row.removeFromRight(90));
        if (step == Step::calibrate)
            meter.setBounds(middle.withTrimmedTop(44).withHeight(14));
    }
    {
        rigChooser.setBounds(middle.withHeight(28).withWidth(320));
        rigDescription.setBounds(middle.withTrimmedTop(36).withHeight(40));
    }
}
} // namespace umbriel::ui
