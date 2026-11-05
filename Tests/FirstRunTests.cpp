// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The first-run setup (N24), headless, on the real processor and editor with a per-run UI settings folder and the
// per-run bass profile store: when it shows (first open with no profile; never with a profile or once done; one editor
// at a time; Settings > Set up Umbriel... re-runs it), the flag in ui-settings.xml (old files read as not done, the
// two-editor merge keeps it), Skip setup at every step changes nothing, Back keeps choices, the trim step is one host
// gesture, the full path with a synthetic bass note calibrates a named profile and loads the chosen rig through the
// rig seam, and every step's controls are named and in focus order.

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/FirstRunWizard.h"
#include "ui/UiSettings.h"

namespace
{
using umbriel::state::Pickups;
using umbriel::ui::FirstRunWizard;
using umbriel::ui::UiSettings;
using umbriel::ui::UiSettingsData;
using Step = FirstRunWizard::Step;
using FlowState = umbriel::ui::CalibrationFlow::State;

constexpr double fs = 48000.0;
constexpr int blockSize = 512;
constexpr double pi = 3.14159265358979323846;

struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-firstrun-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

// Processors made here have no plugin wrapper, so editors skip the first-open check (as in every other category and
// the soak binary); these tests turn it on while they run.
struct ScopedAutoShow
{
    ScopedAutoShow() { FirstRunWizard::setAutoShowWithoutWrapperForTesting(true); }
    ~ScopedAutoShow() { FirstRunWizard::setAutoShowWithoutWrapperForTesting(false); }
};

// A processor as a plugin wrapper (or the standalone) creates it.
std::unique_ptr<UmbrielProcessor> makeProcessor(
    juce::AudioProcessor::WrapperType wrapper = juce::AudioProcessor::wrapperType_Undefined)
{
    juce::AudioProcessor::setTypeOfNextNewPlugin(wrapper);
    auto processor = std::make_unique<UmbrielProcessor>();
    juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
    processor->setRateAndBufferSizeDetails(fs, blockSize);
    processor->prepareToPlay(fs, blockSize);
    return processor;
}

std::unique_ptr<UmbrielEditor> openEditor(UmbrielProcessor& processor)
{
    return std::unique_ptr<UmbrielEditor>(dynamic_cast<UmbrielEditor*>(processor.createEditorIfNeeded()));
}

void closeEditor(UmbrielProcessor& processor, std::unique_ptr<UmbrielEditor>& editor)
{
    if (editor != nullptr)
        processor.editorBeingDeleted(editor.get());
    editor.reset();
}

// A plucked A1 with four partials, scaled to a sample peak (as the calibration wiring tests play it).
std::vector<float> bassNote(double peakDb, double seconds = 2.5)
{
    std::vector<float> v((size_t) (seconds * fs));
    float peak = 0.0f;
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / fs;
        const double attack = t < 0.01 ? 0.5 - 0.5 * std::cos(pi * t / 0.01) : 1.0;
        const double env = attack * std::exp(-t / 1.5);
        v[i] = (float) (env * (std::sin(2.0 * pi * 55.0 * t) + 0.5 * std::sin(2.0 * pi * 110.0 * t + 0.3)
                               + 0.3 * std::sin(2.0 * pi * 165.0 * t + 0.7) + 0.15 * std::sin(2.0 * pi * 220.0 * t + 1.1)));
        peak = std::max(peak, std::abs(v[i]));
    }
    const float scale = (float) std::pow(10.0, peakDb / 20.0) / peak;
    for (auto& s : v)
        s *= scale;
    return v;
}

// A steady 440 Hz sine with the given sample peak.
std::vector<float> sine(double peakDb, double seconds)
{
    std::vector<float> v((size_t) (seconds * fs));
    const double amplitude = std::pow(10.0, peakDb / 20.0);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = (float) (amplitude * std::sin(2.0 * pi * 440.0 * (double) i / fs));
    return v;
}

// Every TooltipWindow in a component tree.
int countTooltipWindows(juce::Component& c)
{
    int n = dynamic_cast<juce::TooltipWindow*>(&c) != nullptr ? 1 : 0;
    for (auto* child : c.getChildren())
        n += countTooltipWindows(*child);
    return n;
}

// Plays mono input through the processor in host blocks, ticking the wizard (and its calibration flow) per block.
void playInto(UmbrielProcessor& processor, FirstRunWizard& wizard, const std::vector<float>& input)
{
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < input.size();)
    {
        wizard.tick();
        const int n = (int) std::min<size_t>((size_t) blockSize, input.size() - pos);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + pos, n);
        processor.processBlock(buffer, midi);
        pos += (size_t) n;
    }
    wizard.tick();
}

class GestureCounter : public juce::AudioProcessorListener
{
public:
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int) override { ++begins; }
    void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override { ++ends; }
    int begins = 0, ends = 0;
};

std::vector<float> parameterSnapshot(UmbrielProcessor& processor)
{
    std::vector<float> values;
    for (auto* p : processor.getParameters())
        values.push_back(p->getValue());
    return values;
}

class FirstRunTests : public juce::UnitTest
{
public:
    FirstRunTests() : juce::UnitTest("First-run setup", "FirstRun") {}

    void runTest() override
    {
        ScratchDir settingsDir;
        UiSettings::setDefaultDirectoryForTesting(settingsDir.dir);
        settingsFile();
        decisions();
        if (!profileStoreIsScratch())
        {
            UiSettings::setDefaultDirectoryForTesting({});
            return;
        }
        noWrapperNoCheck(settingsDir.dir);
        showsOnFirstOpen(settingsDir.dir);
        existingUser(settingsDir.dir);
        flagSet(settingsDir.dir);
        twoEditors(settingsDir.dir);
        settingsMenu(settingsDir.dir);
        closingTheEditorSkips(settingsDir.dir);
        editorTooltips(settingsDir.dir);
        skipAtEveryStep();
        fullPath();
        rigFailure();
        trimChangeClearsCalibration();
        trimMeter();
        accessibility();
        wipeProfiles();
        UiSettings::setDefaultDirectoryForTesting({});
    }

private:
    juce::File profileDirectory()
    {
        return umbriel::state::BassProfileStore::activeDirectory();
    }

    // The tests create and delete profiles: only ever in the per-run folder, never the player's real one.
    bool profileStoreIsScratch()
    {
        beginTest("Precondition: the bass profile store is the per-run test folder");
        const auto dir = profileDirectory();
        const bool scratch = dir.getFileName().startsWith("umbriel-profiles-")
                          && dir.isAChildOf(juce::File::getSpecialLocation(juce::File::tempDirectory));
        expect(scratch, "the profile store must be redirected for tests, got " + dir.getFullPathName());
        return scratch;
    }

    void wipeProfiles()
    {
        for (const auto& f : profileDirectory().findChildFiles(juce::File::findFiles, false))
            f.deleteFile();
    }

    void resetSettings(const juce::File& dir)
    {
        dir.getChildFile(UiSettings::fileName).deleteFile();
        wipeProfiles();
    }

    static bool savedSetupDone(const juce::File& dir) { return UiSettings(dir).load().isSetupDone(); }

    void settingsFile()
    {
        beginTest("UI settings: the setup flag round-trips; old files read as not done; the merge keeps it");
        ScratchDir scratch;
        UiSettings settings(scratch.dir);
        expect(!settings.load().isSetupDone(), "no file: not done");

        // A file written before the flag existed.
        expect(settings.getFile().replaceWithText(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<UMBRIEL_UI_SETTINGS version=\"1\" theme=\"dark\" editorWidth=\"1300\"/>\n"));
        auto old = settings.load();
        expect(old.theme == umbriel::ui::ThemeVariant::dark && old.editorWidth == 1300, "precondition: the old file reads");
        expect(!old.isSetupDone(), "an old file without the flag reads as not done");
        expectEquals(old.setupVersion, 0);

        UiSettingsData done = old;
        done.setupVersion = UiSettingsData::currentSetupVersion;
        expect(settings.save(done));
        expect(settings.load() == done, "round trip");
        expect(settings.load().isSetupDone(), "done after saving");

        for (const char* bad : { "-3", "100000", "abc" })
        {
            expect(settings.getFile().replaceWithText("<UMBRIEL_UI_SETTINGS version=\"1\" setupVersion=\"" + juce::String(bad)
                                                      + "\"/>"));
            expectEquals(settings.load().setupVersion, 0, juce::String("out-of-range setupVersion ") + bad);
        }

        // Two editors: A finishes the setup, B (opened earlier) changes only the theme; neither undoes the other.
        expect(settings.save({}));
        const UiSettingsData baselineA = settings.load(), baselineB = settings.load();
        UiSettingsData a = baselineA;
        a.setupVersion = UiSettingsData::currentSetupVersion;
        expect(settings.saveChanges(baselineA, a));
        UiSettingsData b = baselineB;
        b.theme = umbriel::ui::ThemeVariant::dark;
        expect(settings.saveChanges(baselineB, b));
        const auto merged = settings.load();
        expect(merged.isSetupDone(), "the setup flag survives another editor's later save");
        expect(merged.theme == umbriel::ui::ThemeVariant::dark, "and that editor's theme is kept");
    }

    void decisions()
    {
        beginTest("When it shows: never done and no profile; an existing profile marks it done silently");
        UiSettingsData fresh, done;
        done.setupVersion = UiSettingsData::currentSetupVersion;
        using D = FirstRunWizard::Decision;
        expect(FirstRunWizard::decide(fresh, false, false) == D::show, "first open, no profile: show");
        expect(FirstRunWizard::decide(fresh, true, false) == D::markDone, "a profile exists: existing user");
        expect(FirstRunWizard::decide(fresh, false, true) == D::none, "another editor shows it: not here");
        expect(FirstRunWizard::decide(done, false, false) == D::none, "done: never again on its own");
        expect(FirstRunWizard::decide(done, true, false) == D::none, "done with a profile: nothing");
    }

    void noWrapperNoCheck(const juce::File& dir)
    {
        beginTest("Test and soak binaries: an editor of a processor no plugin wrapper made never runs the first-open "
                  "check; the plugin wrappers and the standalone do");
        expect(!FirstRunWizard::autoShowApplies(juce::AudioProcessor::wrapperType_Undefined),
               "no wrapper: the check is off by default (nothing to switch off in a harness)");
        expect(FirstRunWizard::autoShowApplies(juce::AudioProcessor::wrapperType_VST3), "VST3: on");
        expect(FirstRunWizard::autoShowApplies(juce::AudioProcessor::wrapperType_Standalone), "standalone: on");
        {
            resetSettings(dir);
            auto processor = makeProcessor();
            expect(processor->wrapperType == juce::AudioProcessor::wrapperType_Undefined, "precondition: no wrapper");
            auto editor = openEditor(*processor);
            expect(editor != nullptr && editor->getFirstRun() == nullptr, "no setup without a wrapper");
            closeEditor(*processor, editor);
            expect(!savedSetupDone(dir), "and the settings aren't marked either");
        }
        for (const auto wrapper : { juce::AudioProcessor::wrapperType_VST3, juce::AudioProcessor::wrapperType_Standalone })
        {
            resetSettings(dir);
            auto processor = makeProcessor(wrapper);
            const auto name = juce::String(juce::AudioProcessor::getWrapperTypeDescription(wrapper));
            expect(processor->wrapperType == wrapper, "precondition: made as " + name);
            auto editor = openEditor(*processor);
            expect(editor != nullptr && editor->getFirstRun() != nullptr, name + ": the setup shows on first open");
            if (editor != nullptr && editor->getFirstRun() != nullptr)
            {
                editor->getFirstRun()->skipSetup();
                editor->closeFirstRun();
            }
            closeEditor(*processor, editor);
        }
    }

    void closingTheEditorSkips(const juce::File& dir)
    {
        beginTest("Closing the editor mid-setup counts as Skip setup: first run done, Input trim back, nothing saved");
        resetSettings(dir);
        ScopedAutoShow autoShow;
        auto processor = makeProcessor();
        umbriel::ui::UiModel probe(*processor);
        const float trimBefore = probe.getValue(umbriel::params::input);
        auto editor = openEditor(*processor);
        auto* wizard = editor != nullptr ? editor->getFirstRun() : nullptr;
        expect(wizard != nullptr, "precondition: the setup shows");
        if (wizard == nullptr)
            return;
        wizard->setBassName("Closing bass");
        wizard->next();
        wizard->getTrimControl().getSlider().keyPressed(juce::KeyPress(juce::KeyPress::pageUpKey));
        expect(probe.getValue(umbriel::params::input) > trimBefore + 1.0f, "precondition: the trim was changed");
        closeEditor(*processor, editor);
        expect(savedSetupDone(dir), "first run is done after closing the window mid-setup");
        expect(std::abs(probe.getValue(umbriel::params::input) - trimBefore) < 1.0e-3f, "Input trim put back");
        expect(processor->listProfiles().isEmpty(), "no profile");
        expectEquals(FirstRunWizard::getOpenCount(), 0, "no setup left open");
        auto again = openEditor(*processor);
        expect(again != nullptr && again->getFirstRun() == nullptr, "the next open is bare");
        closeEditor(*processor, again);
    }

    void editorTooltips(const juce::File& dir)
    {
        beginTest("Tooltips: the editor owns one TooltipWindow in plugin hosts, none in the standalone (its window has one)");
        resetSettings(dir);
        UiSettingsData done;
        done.setupVersion = UiSettingsData::currentSetupVersion;
        expect(UiSettings(dir).save(done), "precondition: no first-run setup in the way");
        for (const auto wrapper : { juce::AudioProcessor::wrapperType_VST3, juce::AudioProcessor::wrapperType_Undefined })
        {
            auto processor = makeProcessor(wrapper);
            auto editor = openEditor(*processor);
            const auto name = juce::String(juce::AudioProcessor::getWrapperTypeDescription(wrapper));
            expect(editor != nullptr);
            if (editor == nullptr)
                continue;
            auto* tips = editor->getTooltipWindow();
            expect(tips != nullptr && tips->getParentComponent() == editor.get(), name + ": a TooltipWindow on the editor");
            expectEquals(countTooltipWindows(*editor), 1, name + ": exactly one in the editor");
            closeEditor(*processor, editor);
        }
        auto processor = makeProcessor(juce::AudioProcessor::wrapperType_Standalone);
        auto editor = openEditor(*processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        expect(editor->getTooltipWindow() == nullptr, "standalone: the editor makes none");
        expectEquals(countTooltipWindows(*editor), 0,
                     "standalone: none in the editor, so with the window's own there's one, not two");
        closeEditor(*processor, editor);
    }

    void showsOnFirstOpen(const juce::File& dir)
    {
        beginTest("Shows on the first editor open with no profile; Skip setup marks it done; the next open is bare");
        resetSettings(dir);
        ScopedAutoShow autoShow;
        auto processor = makeProcessor();
        auto editor = openEditor(*processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        auto* wizard = editor->getFirstRun();
        expect(wizard != nullptr, "the setup shows on first open");
        if (wizard == nullptr)
            return;
        expect(wizard->isVisible() && wizard->getParentComponent() == &editor->getContent(), "over the editor content");
        expect(wizard->getStep() == Step::welcome, "starts with the welcome step");
        expectEquals(FirstRunWizard::getOpenCount(), 1);
        expect(!savedSetupDone(dir), "not done while it shows");
        wizard->getSkipButton().onClick();
        expect(wizard->isFinished(), "Skip setup ends it");
        expect(savedSetupDone(dir), "Skip setup marks first run done in the file");
        expectEquals(FirstRunWizard::getOpenCount(), 0);
        editor->closeFirstRun();
        expect(editor->getFirstRun() == nullptr, "removed");
        closeEditor(*processor, editor);

        auto again = openEditor(*processor);
        expect(again != nullptr && again->getFirstRun() == nullptr, "the next open doesn't show it");
        closeEditor(*processor, again);
    }

    void existingUser(const juce::File& dir)
    {
        beginTest("A machine with a bass profile is an existing user: no setup, the flag set silently");
        resetSettings(dir);
        ScopedAutoShow autoShow;
        auto processor = makeProcessor();
        expect(processor->getProfileStore().create("Old bass", Pickups::passive).id.isNotEmpty(), "precondition: a profile");
        expect(!processor->listProfiles().isEmpty(), "precondition: the processor lists it");
        auto editor = openEditor(*processor);
        expect(editor != nullptr && editor->getFirstRun() == nullptr, "no setup for an existing user");
        expect(savedSetupDone(dir), "the flag is set silently");
        closeEditor(*processor, editor);
        wipeProfiles();
    }

    void flagSet(const juce::File& dir)
    {
        beginTest("Setup done: no profile, still no setup");
        resetSettings(dir);
        UiSettingsData done;
        done.setupVersion = UiSettingsData::currentSetupVersion;
        expect(UiSettings(dir).save(done));
        ScopedAutoShow autoShow;
        auto processor = makeProcessor();
        auto editor = openEditor(*processor);
        expect(editor != nullptr && editor->getFirstRun() == nullptr, "done once is done");
        closeEditor(*processor, editor);
    }

    void twoEditors(const juce::File& dir)
    {
        beginTest("Two editors: only one shows the setup");
        resetSettings(dir);
        ScopedAutoShow autoShow;
        auto p1 = makeProcessor(), p2 = makeProcessor();
        auto e1 = openEditor(*p1);
        auto e2 = openEditor(*p2);
        expect(e1 != nullptr && e2 != nullptr);
        if (e1 == nullptr || e2 == nullptr)
            return;
        expect(e1->getFirstRun() != nullptr, "the first editor shows it");
        expect(e2->getFirstRun() == nullptr, "the second doesn't");
        expectEquals(FirstRunWizard::getOpenCount(), 1);
        expect(!e2->openFirstRun(), "Settings > Set up Umbriel... in the second editor defers to the open one");
        expect(e2->getFirstRun() == nullptr, "still one");
        e1->getFirstRun()->skipSetup();
        e1->closeFirstRun();
        expect(e2->openFirstRun() && e2->getFirstRun() != nullptr, "once it's closed, the other editor can run it");
        e2->closeFirstRun();
        closeEditor(*p2, e2);
        closeEditor(*p1, e1);
        expectEquals(FirstRunWizard::getOpenCount(), 0);
        expect(savedSetupDone(dir), "the first editor's Skip reached the file");
    }

    void settingsMenu(const juce::File& dir)
    {
        beginTest("Settings > \"Set up Umbriel...\" re-runs it any time");
        resetSettings(dir);
        UiSettingsData done;
        done.setupVersion = UiSettingsData::currentSetupVersion;
        expect(UiSettings(dir).save(done));
        auto processor = makeProcessor();
        auto editor = openEditor(*processor);
        expect(editor != nullptr && editor->getFirstRun() == nullptr, "precondition: done, so it isn't showing");
        if (editor == nullptr)
            return;
        auto& header = editor->getHeader();
        bool found = false;
        auto menu = header.buildSettingsMenu();
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            if (it.getItem().itemID == umbriel::ui::HeaderBar::runSetup)
                found = it.getItem().text == "Set up Umbriel..." && it.getItem().isEnabled;
        expect(found, "the Settings menu has \"Set up Umbriel...\"");
        expectEquals((int) umbriel::ui::HeaderBar::runSetup, 20, "contract: runSetup = 20");
        header.handleSettingsChoice(umbriel::ui::HeaderBar::runSetup);
        expect(editor->getFirstRun() != nullptr && editor->getFirstRun()->isVisible(), "the menu opens the setup");
        editor->getFirstRun()->skipSetup();
        editor->closeFirstRun();
        closeEditor(*processor, editor);
    }

    // Walks a fresh wizard to `target`, making choices on the way; then Skip setup must leave everything as it was.
    void skipAtEveryStep()
    {
        for (int target = 0; target < FirstRunWizard::numSteps; ++target)
        {
            const auto step = (Step) target;
            beginTest(juce::String("Skip setup at step ") + juce::String(target + 1) + " (" + FirstRunWizard::toString(step)
                      + ") changes nothing");
            wipeProfiles();
            auto processor = makeProcessor();
            umbriel::ui::UiModel model(*processor);
            int loads = 0;
            model.setRigSourceForTesting({ rig("factory:di-starter", "DI starter"), rig("factory:other", "Other") },
                                         [&loads](const juce::String&)
                                         {
                                             ++loads;
                                             return juce::String();
                                         });
            const auto before = parameterSnapshot(*processor);
            const auto activeBefore = model.getActiveProfileId();
            FirstRunWizard wizard(model, { 0.0, 2.0, 2.0, 3.0 });
            int finishedCalls = 0;
            bool completed = true;
            wizard.onFinished = [&](bool c)
            {
                ++finishedCalls;
                completed = c;
            };

            wizard.setPickups(Pickups::active);
            wizard.setBassName("My Alembic");
            for (int s = 0; s < target; ++s)
            {
                if (wizard.getStep() == Step::trim)
                    wizard.getTrimControl().getSlider().keyPressed(juce::KeyPress(juce::KeyPress::pageUpKey));
                if (wizard.getStep() == Step::calibrate)
                    calibrate(*processor, wizard);
                if (wizard.getStep() == Step::rig)
                    wizard.setSelectedRig("factory:other");
                wizard.next();
            }
            expect(wizard.getStep() == step, "precondition: at the step");
            if (target > (int) Step::trim)
                expect(std::abs(model.getValue(umbriel::params::input)) > 1.0f, "precondition: the trim was changed");
            if (target > (int) Step::calibrate)
                expect(wizard.isCalibrated(), "precondition: calibrated, ready to save");
            if (step == Step::calibrate)
            {
                // Mid-recording: the recorder stops and nothing is kept.
                wizard.getCalibratePrimary().onClick();
                expect(wizard.getCalibrationFlow().getState() == FlowState::recordingLoudest, "precondition: recording");
            }

            wizard.skipSetup();
            expect(wizard.isFinished(), "finished");
            expectEquals(finishedCalls, 1, "onFinished once");
            expect(!completed, "reported as skipped");
            expect(processor->listProfiles().isEmpty(), "no profile created");
            expectEquals(model.getActiveProfileId(), activeBefore, "the profile selection is unchanged");
            expectEquals(loads, 0, "no rig loaded");
            expect(model.getCurrentRigId().isEmpty(), "no current rig");
            expect(wizard.getCalibrationFlow().getState() == FlowState::idle, "the calibration stopped");
            const auto after = parameterSnapshot(*processor);
            int changed = 0;
            for (size_t i = 0; i < before.size(); ++i)
                if (std::abs(before[i] - after[i]) > 1.0e-6f)
                    ++changed;
            expectEquals(changed, 0, "every parameter as it was (Input trim put back)");
            expectEquals(FirstRunWizard::getOpenCount(), 0);
        }
        wipeProfiles();
    }

    static umbriel::ui::UiModel::RigEntry rig(const juce::String& id, const juce::String& name)
    {
        umbriel::ui::UiModel::RigEntry r;
        r.id = id;
        r.name = name;
        r.factory = true;
        return r;
    }

    // From the calibrate step's idle state to a usable result (loudest note only).
    void calibrate(UmbrielProcessor& processor, FirstRunWizard& wizard)
    {
        auto& flow = wizard.getCalibrationFlow();
        wizard.getCalibratePrimary().onClick(); // Start
        expect(flow.getState() == FlowState::recordingLoudest, "Start records the loudest note");
        expect(flow.getPickups() == wizard.getPickups(), "with the bass type from step 1");
        playInto(processor, wizard, bassNote(-14.0));
        expect(flow.waitForAnalysis(60000), "the analysis finishes");
        expect(flow.getState() == FlowState::takePrompt,
               juce::String("the loudest note is usable: ") + umbriel::ui::CalibrationFlow::toString(flow.getState()) + ", "
                   + flow.getStatusText());
        expect(wizard.getCalibrateSecondary().isVisible(), "\"Skip this part\" offered for the take");
        wizard.getCalibrateSecondary().onClick();
        expect(wizard.isCalibrated(), "calibrated: " + flow.getStatusText());
    }

    void fullPath()
    {
        beginTest("Full path: bass type, name, trim (one gesture), calibration, rig; Back keeps choices; Finish commits");
        wipeProfiles();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        juce::StringArray loaded;
        model.setRigSourceForTesting({ rig("factory:other", "Other"), rig("factory:di-starter", "DI starter") },
                                     [&loaded](const juce::String& id)
                                     {
                                         loaded.add(id);
                                         return juce::String();
                                     });
        FirstRunWizard wizard(model, { 0.0, 2.0, 2.0, 3.0 });
        int finishedCalls = 0;
        bool completed = false;
        wizard.onFinished = [&](bool c)
        {
            ++finishedCalls;
            completed = c;
        };
        expectEquals(wizard.getSelectedRigId(), juce::String("factory:di-starter"), "the DI starter is preselected");

        // Step 1.
        expect(!wizard.getBackButton().isEnabled(), "no Back on the first step");
        wizard.getActiveButton().setToggleState(true, juce::sendNotificationSync);
        expect(wizard.getPickups() == Pickups::active, "Active chosen");
        wizard.getNameEditor().setText("My Alembic", true);
        wizard.getNextButton().onClick();
        expect(wizard.getStep() == Step::trim, "Next: the trim step");

        // Step 2: one gesture on Input trim.
        GestureCounter gestures;
        processor->addListener(&gestures);
        const float trimBefore = model.getValue(umbriel::params::input);
        expect(wizard.getTrimControl().isBound() && wizard.getTrimControl().isVisible(), "the Input trim control shows");
        wizard.getTrimControl().getSlider().keyPressed(juce::KeyPress(juce::KeyPress::pageUpKey));
        processor->removeListener(&gestures);
        expectEquals(gestures.begins, 1, "one gesture begins");
        expectEquals(gestures.ends, 1, "and ends");
        expect(model.getValue(umbriel::params::input) > trimBefore + 1.0f, "Input trim went up");
        expect(FirstRunWizard::adviseTrim(-80.0f) == FirstRunWizard::TrimAdvice::noSignal, "no signal hint");
        expect(FirstRunWizard::adviseTrim(-25.0f) == FirstRunWizard::TrimAdvice::tooQuiet, "too quiet");
        expect(FirstRunWizard::adviseTrim(-12.0f) == FirstRunWizard::TrimAdvice::good, "-12 dBFS is in the target");
        expect(FirstRunWizard::adviseTrim(-6.0f) == FirstRunWizard::TrimAdvice::good, "-6 dBFS is in the target");
        expect(FirstRunWizard::adviseTrim(-3.0f) == FirstRunWizard::TrimAdvice::hot, "hot");
        expect(FirstRunWizard::adviseTrim(0.0f) == FirstRunWizard::TrimAdvice::clipping, "clipping");
        wizard.refresh();
        expect(wizard.getStatusText().startsWith("No signal"), "silence shows the no-signal hint: " + wizard.getStatusText());
        wizard.next();

        // Step 3.
        expect(wizard.getStep() == Step::calibrate, "the calibrate step");
        calibrate(*processor, wizard);
        expect(wizard.getBodyText().contains("My Alembic"), "the step names the profile it will save: " + wizard.getBodyText());
        expect(processor->listProfiles().isEmpty(), "nothing saved before Finish");
        wizard.next();

        // Step 4.
        expect(wizard.getStep() == Step::rig, "the rig step");
        expect(wizard.getRigChooser().isVisible(), "the rig list shows");
        expectEquals(wizard.getRigChooser().getText(), juce::String("DI starter"), "the DI starter preselected in the list");
        wizard.getRigChooser().setSelectedItemIndex(0, juce::sendNotificationSync);
        expectEquals(wizard.getSelectedRigId(), juce::String("factory:other"), "the player picks another rig");
        wizard.next();
        expect(wizard.getStep() == Step::done, "the done step");
        expectEquals(wizard.getNextButton().getButtonText(), juce::String("Finish"));
        expect(wizard.getBodyText().contains("Bass profile picker"), "where things are: " + wizard.getBodyText());

        // Back keeps every choice.
        for (int i = 0; i < 4; ++i)
            wizard.getBackButton().onClick();
        expect(wizard.getStep() == Step::welcome, "back to the start");
        expect(wizard.getPickups() == Pickups::active, "Back keeps the bass type");
        expectEquals(wizard.getBassName(), juce::String("My Alembic"), "and the name");
        expect(model.getValue(umbriel::params::input) > trimBefore + 1.0f, "and the trim");
        expect(wizard.isCalibrated(), "and the calibration");
        expectEquals(wizard.getSelectedRigId(), juce::String("factory:other"), "and the rig");
        for (int i = 0; i < 4; ++i)
            wizard.next();
        expect(wizard.getStep() == Step::done, "forward again");
        expect(loaded.isEmpty() && processor->listProfiles().isEmpty(), "still nothing committed");

        // Finish.
        expect(wizard.finish(), "Finish: " + wizard.getStatusText());
        expectEquals(finishedCalls, 1);
        expect(completed, "reported as completed");
        const auto profiles = processor->listProfiles();
        expectEquals(profiles.size(), 1, "one profile");
        if (profiles.size() == 1)
        {
            expectEquals(profiles[0].name, juce::String("My Alembic"), "named in step 1");
            expect(profiles[0].pickups == Pickups::active, "with the pickups from step 1");
            expect(profiles[0].calibrated, "calibrated");
            expectEquals(model.getActiveProfileId(), profiles[0].id, "and active");
        }
        expect(loaded == juce::StringArray { "factory:other" }, "the chosen rig loaded through the rig API once");
        expectEquals(model.getCurrentRigId(), juce::String("factory:other"));
        wipeProfiles();
        processor->selectProfile({});

        beginTest("Full path with no name and no calibration: Finish loads the rig and creates no profile");
        umbriel::ui::UiModel model2(*processor);
        FirstRunWizard plain(model2, { 0.0, 2.0, 2.0, 3.0 });
        for (int i = 0; i < 4; ++i)
            plain.next();
        expect(plain.getBodyText().contains("Not calibrated"), "the done step says so: " + plain.getBodyText());
        expect(plain.finish(), "finish");
        expect(processor->listProfiles().isEmpty(), "no profile without a calibration");
        expectEquals(model2.getCurrentRigId(), juce::String("factory:di-starter"), "the DI starter loaded");
        expectEquals(plain.getProfileName(), juce::String("My bass"), "the default name");
    }

    void rigFailure()
    {
        beginTest("A rig that fails to load commits nothing and says why; Finish again finishes without it, one profile");
        wipeProfiles();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        int attempts = 0;
        model.setRigSourceForTesting({ rig("factory:di-starter", "DI starter") },
                                     [&attempts](const juce::String&)
                                     {
                                         ++attempts;
                                         return juce::String("the capture is missing");
                                     });
        FirstRunWizard wizard(model, { 0.0, 2.0, 2.0, 3.0 });
        wizard.setBassName("Rigless");
        wizard.next();
        wizard.next();
        calibrate(*processor, wizard);
        wizard.next();
        wizard.next();
        expect(wizard.getStep() == Step::done && wizard.isCalibrated(), "precondition: calibrated, on the done step");

        expect(!wizard.finish(), "Finish fails");
        expect(!wizard.isFinished(), "still open");
        expectEquals(attempts, 1, "the rig was tried");
        expect(processor->listProfiles().isEmpty(), "no profile saved while the rig failed (nothing committed)");
        expect(wizard.isCalibrated(), "the calibration is kept for the next Finish");
        expect(model.getCurrentRigId().isEmpty(), "no rig");
        const auto status = wizard.getStatusText();
        expect(status.contains("DI starter") && status.contains("the capture is missing") && status.contains("Finish again"),
               "the reason, readably, and the way on: " + status);

        // Back and forward again: the done step says what Finish will do now.
        wizard.back();
        wizard.next();
        expect(wizard.getBodyText().contains("couldn't load"), "the done step says the rig is left out: " + wizard.getBodyText());

        const bool finishedAgain = wizard.finish();
        expect(finishedAgain, "Finish again finishes: " + wizard.getStatusText());
        expect(wizard.isFinished(), "finished");
        expectEquals(attempts, 1, "the failed rig isn't retried");
        const auto profiles = processor->listProfiles();
        expectEquals(profiles.size(), 1, "exactly one profile");
        if (profiles.size() == 1)
        {
            expectEquals(profiles[0].name, juce::String("Rigless"));
            expectEquals(model.getActiveProfileId(), profiles[0].id, "selected");
        }
        expect(model.getCurrentRigId().isEmpty(), "still no rig");
        wipeProfiles();
        processor->selectProfile({});
    }

    void trimChangeClearsCalibration()
    {
        beginTest("Input trim changed after calibrating clears the calibration, with the reason; Finish saves no profile");
        wipeProfiles();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        FirstRunWizard wizard(model, { 0.0, 2.0, 2.0, 3.0 });
        wizard.next();
        wizard.next();
        calibrate(*processor, wizard);
        expect(wizard.isCalibrated(), "precondition: calibrated");

        // Back to the trim step, turn it, Next: the calibration measured the old trim.
        wizard.back();
        expect(wizard.getStep() == Step::trim && wizard.isCalibrated(), "Back alone keeps it");
        wizard.getTrimControl().getSlider().keyPressed(juce::KeyPress(juce::KeyPress::pageUpKey));
        wizard.next();
        expect(wizard.getStep() == Step::calibrate, "the calibrate step");
        expect(!wizard.isCalibrated(), "the calibration is cleared");
        expect(wizard.getCalibrationFlow().getState() == FlowState::idle, "back to Start");
        expect(wizard.getStatusText().contains("Input trim changed"), "the reason: " + wizard.getStatusText());
        expectEquals(wizard.getCalibratePrimary().getButtonText(), juce::String("Start"));

        // Calibrated again at the new trim, then the host moves the trim: the next tick clears it too.
        calibrate(*processor, wizard);
        expect(wizard.isCalibrated(), "calibrated again at the new trim");
        expect(wizard.getStatusText().contains("Input trim changed") == false, "the old reason is gone");
        wizard.next();
        wizard.next();
        expect(wizard.getStep() == Step::done && wizard.getBodyText().contains("Finish saves"),
               "precondition: the done step offers to save: " + wizard.getBodyText());
        model.setValue(umbriel::params::input, model.getValue(umbriel::params::input) - 3.0f);
        wizard.tick();
        expect(!wizard.isCalibrated(), "a trim change from the host clears it");
        expect(wizard.getBodyText().contains("Not calibrated yet (Input trim changed"),
               "the done step says so at once: " + wizard.getBodyText());
        expect(wizard.finish(), "Finish");
        expect(processor->listProfiles().isEmpty(), "no profile from a stale calibration");
        wipeProfiles();
        processor->selectProfile({});
    }

    void trimMeter()
    {
        beginTest("Trim step: the meter, the peak readout and the guidance follow the input level");
        wipeProfiles();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        FirstRunWizard wizard(model, { 0.0, 2.0, 2.0, 3.0 });
        wizard.setBounds(0, 0, 1210, 782); // the meter skips sub-pixel changes, so it needs a real width
        wizard.next();
        expect(wizard.getStep() == Step::trim, "precondition: the trim step");
        wizard.tick();
        expect(wizard.getStatusText().startsWith("No signal"), "silence: " + wizard.getStatusText());
        expect(wizard.getMeterLevel() < 0.01f, "the meter at the floor");

        struct Level
        {
            double db;
            FirstRunWizard::TrimAdvice advice;
            const char* text;
        };
        // Rising levels: the held peak follows each at once.
        for (const auto& level : { Level { -30.0, FirstRunWizard::TrimAdvice::tooQuiet, "A bit quiet" },
                                   Level { -9.0, FirstRunWizard::TrimAdvice::good, "Good" },
                                   Level { -3.0, FirstRunWizard::TrimAdvice::hot, "A little hot" } })
        {
            const auto where = juce::String(level.db, 0) + " dBFS";
            playInto(*processor, wizard, sine(level.db, 0.2));
            model.poll(); // as the editor's timer does
            wizard.tick();
            // The input meter reads after the Sub HPF and DC block (each sine starts abruptly): within a dB and a half.
            const float held = wizard.getPeakHoldDb();
            expectWithinAbsoluteError(held, (float) level.db, 1.5f, where + ": the held peak");
            expect(FirstRunWizard::adviseTrim(held) == level.advice, where + ": the advice");
            expect(wizard.getStatusText().startsWith(level.text), where + ": the guidance: " + wizard.getStatusText());
            expectEquals(wizard.getTrimReadoutText(), "Peak " + umbriel::ui::UiModel::formatDb(held), where + ": the readout");
            expectWithinAbsoluteError(wizard.getMeterLevel(), umbriel::ui::MeterBar::fromDb(held), 0.02f,
                                      where + ": the meter");
        }
        wizard.skipSetup();
    }

    void accessibility()
    {
        beginTest("Accessibility: every step's controls are named, and Tab goes controls -> Next -> Back -> Skip setup");
        wipeProfiles();
        auto processor = makeProcessor();
        umbriel::ui::UiModel model(*processor);
        FirstRunWizard wizard(model, { 0.0, 2.0, 2.0, 3.0 });
        wizard.setBounds(0, 0, 1210, 782);
        expect(wizard.getTitle().isNotEmpty(), "the overlay is named");
        expect(wizard.isKeyboardFocusContainer(), "Tab stays inside the setup");
        auto& next = wizard.getNextButton();
        auto& back = wizard.getBackButton();
        auto& skip = wizard.getSkipButton();
        const std::vector<juce::Component*> known { &wizard.getPassiveButton(), &wizard.getActiveButton(),
                                                    &wizard.getNameEditor(), &wizard.getTrimControl().getFocusTarget(),
                                                    &wizard.getCalibratePrimary(), &wizard.getCalibrateSecondary(),
                                                    &wizard.getRigChooser(), &next, &back, &skip };
        const std::vector<std::vector<juce::Component*>> expected {
            { &wizard.getPassiveButton(), &wizard.getActiveButton(), &wizard.getNameEditor(), &next, &skip },
            { &wizard.getTrimControl().getFocusTarget(), &next, &back, &skip },
            { &wizard.getCalibratePrimary(), &next, &back, &skip },
            { &wizard.getRigChooser(), &next, &back, &skip },
            { &next, &back, &skip },
        };
        for (int s = 0; s < FirstRunWizard::numSteps; ++s)
        {
            const auto where = juce::String("step ") + juce::String(s + 1);
            expect((int) wizard.getStep() == s, where + ": precondition");
            auto order = juce::KeyboardFocusTraverser().getAllComponents(&wizard);
            order.erase(std::remove_if(order.begin(), order.end(),
                                       [&](juce::Component* c)
                                       { return std::find(known.begin(), known.end(), c) == known.end(); }),
                        order.end());
            expect(order == expected[(size_t) s], where + ": focus order (" + juce::String((int) order.size()) + " controls)");
            for (auto* c : order)
                expect(c->getTitle().trim().isNotEmpty(), where + ": an unnamed control");
            wizard.next();
        }
        wizard.skipSetup();
    }
};

static FirstRunTests firstRunTests;
} // namespace
