// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// The "Bass-ready" first-run setup (N24): an overlay over the editor, like the Calibrate dialog, in five steps:
// (1) welcome, bass type and an optional name; (2) input trim with a live meter and target guidance; (3) calibrate
// (CalibrationFlow with the chosen bass type); (4) a starting rig (UiModel's rig API, the DI starter preselected);
// (5) where things are. Back, Next and Skip setup on every step. Nothing is committed before Finish: the rig is loaded
// and the profile saved and selected only then, so Skip setup at any point leaves everything as it was (the trim
// is put back too). Either way the owner marks first run done. Message thread only.

#include <functional>
#include <vector>

#include "BoundControl.h"
#include "CalibrationFlow.h"
#include "UiSettings.h"
#include "Widgets.h"

namespace umbriel::ui
{
class FirstRunWizard : public juce::Component, private juce::Timer
{
public:
    enum class Step
    {
        welcome,
        trim,
        calibrate,
        rig,
        done,
    };
    static constexpr int numSteps = 5;
    static const char* toString(Step s) noexcept;

    explicit FirstRunWizard(UiModel& model, CalibrationFlow::Timing timing = {}, CalibrationFlow::Clock clock = {});
    ~FirstRunWizard() override;

    // Called once, after Finish (true) or Skip setup (false). The owner marks first run done and removes the wizard
    // (asynchronously is fine).
    std::function<void(bool completed)> onFinished;

    // ---- When it shows --------------------------------------------------------------------------------------------
    enum class Decision
    {
        show,
        markDone, // an existing user (a bass profile exists): set the flag silently
        none,
    };
    // On an editor's first open: shows when setup was never done and no bass profile exists, and no other editor
    // in this process is showing it.
    static Decision decide(const UiSettingsData& settings, bool hasProfile, bool anotherOpen) noexcept;
    // Wizards open (constructed and not yet finished) in this process.
    static int getOpenCount() noexcept;
    // The automatic first-open check runs only for a processor a plugin wrapper or the standalone created (its
    // wrapperType). A processor created directly, as in the test and soak binaries, never shows it on its own and so
    // never reads or marks the machine's real settings; the FirstRun tests turn it on for those. The Settings menu
    // works either way.
    static bool autoShowApplies(juce::AudioProcessor::WrapperType wrapper) noexcept;
    static void setAutoShowWithoutWrapperForTesting(bool enabled) noexcept;

    // ---- Navigation -----------------------------------------------------------------------------------------------
    Step getStep() const noexcept { return step; }
    int getStepNumber() const noexcept { return (int) step + 1; }
    void back();
    void next();   // on the last step: finish()
    // Commits: loads the rig, then saves and selects the profile (if calibrated). A rig that fails to load commits
    // nothing and returns false with the reason; the next Finish goes on without that rig. A profile that fails to
    // save also returns false with the reason.
    bool finish();
    void skipSetup();
    bool isFinished() const noexcept { return finished; }

    // ---- Choices --------------------------------------------------------------------------------------------------
    void setPickups(umbriel::state::Pickups pickups);
    umbriel::state::Pickups getPickups() const noexcept;
    void setBassName(const juce::String& name) { nameEditor.setText(name, false); }
    juce::String getBassName() const { return nameEditor.getText(); }
    juce::String getProfileName() const; // the name, trimmed, or "My bass"
    void setSelectedRig(const juce::String& id);
    juce::String getSelectedRigId() const { return selectedRig; }
    const std::vector<UiModel::RigEntry>& getRigs() const noexcept { return rigs; }

    // ---- Trim step guidance ---------------------------------------------------------------------------------------
    enum class TrimAdvice
    {
        noSignal,
        tooQuiet,
        good,
        hot,
        clipping,
    };
    // From the held input peak (dBFS, after Input trim).
    static TrimAdvice adviseTrim(float peakHoldDb) noexcept;
    static juce::String adviceText(TrimAdvice advice);
    float getPeakHoldDb() const noexcept { return peakHoldDb; }

    // ---- Calibrate step -------------------------------------------------------------------------------------------
    CalibrationFlow& getCalibrationFlow() noexcept { return flow; }
    bool isCalibrated() const noexcept { return flow.getState() == CalibrationFlow::State::result; }

    // ---- For tests ------------------------------------------------------------------------------------------------
    juce::TextButton& getBackButton() noexcept { return backButton; }
    juce::TextButton& getNextButton() noexcept { return nextButton; }
    juce::TextButton& getSkipButton() noexcept { return skipButton; }
    juce::TextButton& getPassiveButton() noexcept { return passive; }
    juce::TextButton& getActiveButton() noexcept { return active; }
    juce::TextEditor& getNameEditor() noexcept { return nameEditor; }
    BoundControl& getTrimControl() noexcept { return trim; }
    juce::TextButton& getCalibratePrimary() noexcept { return calPrimary; }
    juce::TextButton& getCalibrateSecondary() noexcept { return calSecondary; }
    juce::ComboBox& getRigChooser() noexcept { return rigChooser; }
    juce::String getStatusText() const { return status.getText(); }
    juce::String getBodyText() const { return body.getText(); }
    juce::String getTrimReadoutText() const { return trimReadout.getText(); }
    float getMeterLevel() const noexcept { return meter.getLevel(); }
    // One timer tick (the calibration flow and the meters), as the 30 Hz timer runs it.
    void tick();
    // Shows the current step.
    void refresh();

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;

private:
    void timerCallback() override { tick(); }
    void goTo(Step s);
    void leaveCalibrateStep();
    void checkCalibrationStillValid();
    void startCalibration(bool retry);
    juce::String getRigName(const juce::String& id) const;
    void complete(bool completed);
    void calPrimaryClicked();
    void calSecondaryClicked();
    juce::Rectangle<int> cardBounds() const;

    UiModel& model;
    CalibrationFlow flow;
    Step step = Step::welcome;
    bool finished = false, profileSaved = false, rigLoaded = false;
    float initialTrim = 0.0f;
    float calibrationTrim = 0.0f; // Input trim when the calibration started
    float peakHoldDb = engine::Engine::meterFloorDb;
    double peakHeldAt = 0.0;
    std::vector<UiModel::RigEntry> rigs;
    juce::String selectedRig, finishError;
    juce::String failedRig;       // a rig Finish couldn't load: the next Finish goes on without it
    juce::String calibrationNote; // why a calibration was cleared (trim or bass type changed afterwards)

    juce::Label stepLabel, title, body, status, countdown, nameLabel, trimReadout, rigDescription;
    juce::TextButton passive { "Passive" }, active { "Active" };
    juce::TextEditor nameEditor;
    BoundControl trim;
    MeterBar meter { false, Token::meterLow };
    juce::TextButton calPrimary, calSecondary;
    juce::ComboBox rigChooser;
    juce::TextButton skipButton { "Skip setup" }, backButton { "Back" }, nextButton { "Next" };
};
} // namespace umbriel::ui
