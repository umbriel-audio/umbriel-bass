// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Native UI foundation (N18): the real editor on the real processor, created headless (and briefly on screen for the
// timer lifecycle): open/close cycling (500x), every main-panel control bound to the parameter its ID names, placeholders
// for absent IDs, the generated Dev panel's completeness, the theme switch, the missing-file "Locate..." path. N20: the
// slot card's states (changed, missing, located), the EQ order, the UI settings file (round trip, damage, atomic write)
// and its use for theme and size, resizing at a fixed aspect ratio, and the "embed my capture files" setting.

#include <algorithm>
#include <functional>
#include <map>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/UiSettings.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
using umbriel::ui::BoundControl;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File stateFixtures { UMBRIEL_STATE_FIXTURES };

std::unique_ptr<UmbrielEditor> openEditor(UmbrielProcessor& processor)
{
    return std::unique_ptr<UmbrielEditor>(dynamic_cast<UmbrielEditor*>(processor.createEditorIfNeeded()));
}

// What a plugin wrapper does when the host closes the editor.
void closeEditor(UmbrielProcessor& processor, std::unique_ptr<UmbrielEditor>& editor)
{
    if (editor == nullptr)
        return;
    processor.editorBeingDeleted(editor.get());
    editor.reset();
}

float physical(const juce::RangedAudioParameter& parameter)
{
    return parameter.convertFrom0to1(parameter.getValue());
}

// A processor with parameters the registry doesn't have yet: stands in for a later build's new parameter.
class FutureProcessor : public juce::AudioProcessor
{
public:
    FutureProcessor()
    {
        addParameter(splitFreq = new juce::AudioParameterFloat(juce::ParameterID { "splitFreq", 3 }, "Split",
                                                               juce::NormalisableRange<float>(50.0f, 1000.0f), 150.0f));
        addParameter(trueDi = new juce::AudioParameterBool(juce::ParameterID { "trueDi", 3 }, "True DI", false));
        addParameter(mode = new juce::AudioParameterChoice(juce::ParameterID { "mode", 4 }, "Mode",
                                                           juce::StringArray { "Full", "Split" }, 1));
        addParameter(blend = new juce::AudioParameterFloat(juce::ParameterID { "blend", 4 }, "Blend",
                                                           juce::NormalisableRange<float>(0.0f, 100.0f), 50.0f));
        addParameter(levelLock = new juce::AudioParameterBool(juce::ParameterID { "levelLock", 4 }, "Level Lock", true));
        addParameter(cleanLpf = new juce::AudioParameterFloat(juce::ParameterID { "cleanLpf", 4 }, "Clean LPF",
                                                              juce::NormalisableRange<float>(1000.0f, 20000.0f), 20000.0f));
        addParameter(ampHpf = new juce::AudioParameterFloat(juce::ParameterID { "ampHpf", 4 }, "Amp HPF",
                                                            juce::NormalisableRange<float>(20.0f, 500.0f), 20.0f));
    }
    const juce::String getName() const override { return "Future"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

    juce::AudioParameterFloat* splitFreq = nullptr;
    juce::AudioParameterBool* trueDi = nullptr;
    juce::AudioParameterChoice* mode = nullptr;
    juce::AudioParameterFloat* blend = nullptr;
    juce::AudioParameterBool* levelLock = nullptr;
    juce::AudioParameterFloat* cleanLpf = nullptr;
    juce::AudioParameterFloat* ampHpf = nullptr;

    juce::RangedAudioParameter* find(const juce::String& id) const
    {
        for (auto* parameter : getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter); ranged != nullptr && ranged->getParameterID() == id)
                return ranged;
        return nullptr;
    }
};

// A scratch folder per run for the UI settings file (never the player's real app data).
struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-ui-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

class UiTests : public juce::UnitTest
{
public:
    UiTests() : juce::UnitTest("Native UI", "Ui") {}

    void runTest() override
    {
        ScratchDir settingsDir;
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting(settingsDir.dir);
        openCloseTests();
        timerLifecycleTests();
        bindingTests();
        placeholderTests();
        devPanelTests();
        themeTests();
        slotTests();
        slotCardTests();
        eqOrderTests();
        settingsFileTests();
        settingsPersistenceTests();
        settingsMergeTests();
        resizeTests();
        embedToggleTests();
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting({});
    }

private:
    void openCloseTests()
    {
        beginTest("Editor opens and closes 500 times on the real processor without leaking listeners");
        {
            UmbrielProcessor processor;
            const int desktopComponents = juce::Desktop::getInstance().getNumComponents();
            int opened = 0;
            for (int i = 0; i < 500; ++i)
            {
                auto editor = openEditor(processor);
                expect(editor != nullptr, "createEditor must return an UmbrielEditor");
                if (editor == nullptr)
                    break;
                ++opened;
                expect(processor.getActiveEditor() == editor.get());
                editor->refreshNow();
                if (i % 50 == 0)
                {
                    editor->setDevPanelShown(true);
                    editor->refreshNow();
                    editor->setDevPanelShown(false);
                }
                if (i % 25 == 0)
                    editor->setSizeConstrained(editor->getWidth() + (i % 2 == 0 ? 120 : -120), editor->getHeight());
                if (i % 25 == 0) // N3: pages replaced the drawers; open a different page each time
                    editor->getMainPanel().selectStation(
                        umbriel::ui::allStations[(size_t) (i / 25) % std::size(umbriel::ui::allStations)]);
                closeEditor(processor, editor);
                expect(processor.getActiveEditor() == nullptr);
            }
            expectEquals(opened, 500);
            expectEquals(juce::Desktop::getInstance().getNumComponents(), desktopComponents);

            // Attachments that outlived their editor would be called here (a crash, or an ASan report on CI).
            for (auto* parameter : processor.getParameters())
            {
                parameter->setValueNotifyingHost(1.0f - parameter->getValue());
                parameter->setValueNotifyingHost(parameter->getDefaultValue());
            }
        }
    }

    void timerLifecycleTests()
    {
        beginTest("The refresh timer runs only while the editor is on screen");
        {
            UmbrielProcessor processor;
            auto editor = openEditor(processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            expect(!editor->isRefreshTimerRunning(), "a detached editor must not run its timer");

            juce::Component window;
            window.setSize(editor->getWidth(), editor->getHeight());
            window.addAndMakeVisible(*editor);
            window.addToDesktop(0);
            expect(editor->getPeer() != nullptr, "precondition: the test window has a native peer");
            window.setVisible(true);
            expect(editor->isRefreshTimerRunning(), "an editor on screen refreshes");
            window.setVisible(false);
            expect(!editor->isRefreshTimerRunning(), "hiding the window stops the timer");
            window.setVisible(true);
            expect(editor->isRefreshTimerRunning(), "showing it again restarts the timer");
            editor->setVisible(false);
            expect(!editor->isRefreshTimerRunning(), "hiding the editor stops the timer");
            editor->setVisible(true);
            expect(editor->isRefreshTimerRunning());
            window.removeChildComponent(editor.get());
            expect(!editor->isRefreshTimerRunning(), "detaching the editor from its window stops the timer");
            window.removeFromDesktop();
            closeEditor(processor, editor);
        }
    }

    // Moves the control away from its value, checks the parameter followed, then moves the parameter and checks the
    // control followed.
    void checkRoundTrip(BoundControl& control, juce::RangedAudioParameter& parameter)
    {
        const auto id = control.getParameterId();
        switch (control.getShape())
        {
            case BoundControl::Shape::knob:
            {
                auto& slider = control.getSlider();
                const double proportion = slider.valueToProportionOfLength(slider.getValue()) > 0.5 ? 0.2 : 0.8;
                slider.setValue(slider.proportionOfLengthToValue(proportion), juce::sendNotificationSync);
                const auto range = parameter.getNormalisableRange();
                expectWithinAbsoluteError(physical(parameter), (float) slider.getValue(),
                                          juce::jmax(1.0e-3f, range.interval), id + ": knob -> parameter");
                expect(std::abs(parameter.getValue() - parameter.getDefaultValue()) > 1.0e-3f,
                       id + ": the knob must have moved the parameter away from its default");
                parameter.setValueNotifyingHost(parameter.getDefaultValue());
                expectWithinAbsoluteError((float) slider.getValue(), physical(parameter),
                                          juce::jmax(1.0e-3f, range.interval), id + ": parameter -> knob");
                break;
            }
            case BoundControl::Shape::toggle:
            {
                auto& toggle = control.getToggle();
                const bool before = toggle.getToggleState();
                toggle.setToggleState(!before, juce::sendNotificationSync);
                expect((parameter.getValue() > 0.5f) == !before, id + ": toggle -> parameter");
                parameter.setValueNotifyingHost(before ? 1.0f : 0.0f);
                expect(toggle.getToggleState() == before, id + ": parameter -> toggle");
                break;
            }
            case BoundControl::Shape::choice:
            {
                auto& combo = control.getCombo();
                const int count = combo.getNumItems();
                expectEquals(count, parameter.getNumSteps(), id + ": one item per choice");
                const int before = combo.getSelectedItemIndex();
                const int target = (before + 1) % juce::jmax(1, count);
                combo.setSelectedItemIndex(target, juce::sendNotificationSync);
                expectEquals(juce::roundToInt(physical(parameter)), target, id + ": choice -> parameter");
                parameter.setValueNotifyingHost(parameter.convertTo0to1((float) before));
                expectEquals(combo.getSelectedItemIndex(), before, id + ": parameter -> choice");
                break;
            }
        }
    }

    void bindingTests()
    {
        beginTest("Every main-panel control is bound to the parameter its ID names");
        {
            UmbrielProcessor processor;
            auto editor = openEditor(processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            auto& panel = editor->getMainPanel();
            const auto controls = panel.getControls();

            // N3 binding rule: every registry parameter has exactly one BoundControl in the editor. The window holds
            // the tuner's two; each page (all eight, hidden ones included) holds the rest; the header holds none (its
            // Full / Lite is a mirror of Quality, which is bound on Amp + Cab).
            std::function<void(juce::Component&, std::vector<BoundControl*>&)> collect =
                [&](juce::Component& c, std::vector<BoundControl*>& out)
            {
                if (auto* control = dynamic_cast<BoundControl*>(&c))
                    out.push_back(control);
                for (auto* child : c.getChildren())
                    collect(*child, out);
            };
            {
                std::vector<BoundControl*> fromWindowAndPages, inWindow;
                collect(panel.getHero(), inWindow);
                fromWindowAndPages = inWindow;
                for (auto s : umbriel::ui::allStations)
                {
                    std::vector<BoundControl*> onPage;
                    collect(panel.getPageHost().getPage(s), onPage);
                    expectGreaterThan((int) onPage.size(), 0, umbriel::ui::stationName(s) + ": its page binds controls");
                    fromWindowAndPages.insert(fromWindowAndPages.end(), onPage.begin(), onPage.end());
                }
                juce::StringArray windowIds;
                for (auto* control : inWindow)
                    windowIds.add(control->getParameterId());
                windowIds.sort(false);
                expectEquals(windowIds.joinIntoString(","),
                             juce::String(umbriel::params::tunerMute) + "," + umbriel::params::tunerReference,
                             "the window binds exactly the tuner's Mute and A4");
                std::map<juce::String, int> perId;
                for (auto* control : fromWindowAndPages)
                    ++perId[control->getParameterId()];
                for (const auto& spec : umbriel::params::registry)
                    expectEquals(perId[spec.id], 1, juce::String(spec.id) + ": BoundControls in the window and the pages");
                expectEquals((int) perId.size(), (int) umbriel::params::registry.size(),
                             "the window and the pages bind nothing outside the registry");
                std::vector<BoundControl*> inHeader;
                collect(editor->getHeader(), inHeader);
                expectEquals((int) inHeader.size(), 0, "the header holds no BoundControl (Full / Lite is a mirror)");
                expect(std::is_permutation(fromWindowAndPages.begin(), fromWindowAndPages.end(), controls.begin(),
                                           controls.end()),
                       "getControls() reports exactly the window's and the pages' BoundControls");
            }

            // N3: the pages hold their controls even while hidden; getControls() must find those too, and every
            // BoundControl in the editor must be one it reports (the chain row's mirrors are not BoundControls).
            int onHiddenPages = 0;
            for (auto* control : controls)
            {
                bool shown = true;
                for (juce::Component* c = control; c != nullptr && c != editor.get(); c = c->getParentComponent())
                    shown = shown && c->isVisible();
                onHiddenPages += shown ? 0 : 1;
            }
            expectGreaterThan(onHiddenPages, 0, "precondition: getControls() looks into the hidden pages");
            {
                std::function<int(juce::Component&)> countBound = [&](juce::Component& c)
                {
                    int n = dynamic_cast<BoundControl*>(&c) != nullptr ? 1 : 0;
                    for (auto* child : c.getChildren())
                        n += countBound(*child);
                    return n;
                };
                expectEquals(countBound(editor->getMainPanel()) + countBound(editor->getHeader()), (int) controls.size(),
                             "every BoundControl in the editor is one the panel reports");
            }

            int bound = 0;
            juce::StringArray seen;
            for (auto* control : controls)
            {
                const auto id = control->getParameterId();
                expect(!seen.contains(id), id + " appears twice on the main panel");
                seen.add(id);
                auto* parameter = processor.parameters.getParameter(id);
                expect(control->isBound() == (parameter != nullptr), id + ": bound exactly when the parameter exists");
                if (parameter == nullptr)
                {
                    expect(!control->isEnabled(), id + ": a placeholder must be disabled");
                    continue;
                }
                expect(control->getParameter() == parameter, id + ": bound to a different parameter");
                checkRoundTrip(*control, *parameter);
                ++bound;
            }
            // Every parameter that exists today has a home on the main panel (the window or a page).
            expectGreaterOrEqual(bound, (int) umbriel::params::registry.size(),
                                 "precondition: the panel bound every registry parameter");
            for (const auto& spec : umbriel::params::registry)
                expect(seen.contains(spec.id), juce::String(spec.id) + " has no control on the main panel");

            namespace ids = umbriel::ui::ids;
            for (const auto* id : { ids::splitFreq, ids::splitSlope, ids::splitOverlap, ids::cleanLevel, ids::ampLevel,
                                    ids::lowGlue, ids::drive, ids::grunt, ids::attack, ids::cabPlacement, ids::fizzAuto,
                                    ids::fizzFreq, ids::trueDi, ids::mode, ids::blend, ids::levelLock, ids::cleanLpf, ids::ampHpf })
                expect(seen.contains(id), juce::String(id) + " (parameter contract) has no main-panel control");
            closeEditor(processor, editor);
        }
    }

    void placeholderTests()
    {
        beginTest("Placeholders for absent IDs are disabled and light up when the parameter exists");
        {
            UmbrielProcessor processor;
            FutureProcessor future;
            namespace pid = umbriel::params;

            // Today's registry without compMix, as if it hadn't been added yet.
            umbriel::ui::UiModel without(processor, [&processor](const juce::String& id) -> juce::RangedAudioParameter*
                                         { return id == pid::compMix ? nullptr : processor.parameters.getParameter(id); });
            umbriel::ui::MainPanel before(without);
            auto* mix = before.findControl(pid::compMix);
            expect(mix != nullptr && !mix->isBound() && !mix->isEnabled(), "absent compMix must be a disabled placeholder");

            // A later build with splitFreq and trueDi: the same panel code binds them.
            umbriel::ui::UiModel with(processor, [&](const juce::String& id) -> juce::RangedAudioParameter*
                                      {
                                          if (auto* parameter = future.find(id))
                                              return parameter;
                                          return processor.parameters.getParameter(id);
                                      });
            umbriel::ui::MainPanel after(with);
            for (auto [id, parameter] : { std::pair<const char*, juce::RangedAudioParameter*> { "splitFreq", future.splitFreq },
                                          { "trueDi", future.trueDi }, { "mode", future.mode }, { "blend", future.blend },
                                          { "levelLock", future.levelLock }, { "cleanLpf", future.cleanLpf },
                                          { "ampHpf", future.ampHpf } })
            {
                auto* control = after.findControl(id);
                expect(control != nullptr, juce::String(id) + " has no control");
                if (control == nullptr)
                    continue;
                expect(control->isBound() && control->isEnabled(), juce::String(id) + " must light up once it exists");
                expect(control->getParameter() == parameter);
                checkRoundTrip(*control, *parameter);
            }
            auto* liveMix = after.findControl(pid::compMix);
            expect(liveMix != nullptr && liveMix->isBound() && liveMix->isEnabled(), "existing compMix must be live");

            // Without the injected lookup, the contract IDs are placeholders exactly while the registry lacks them. In
            // Blend mode, where the Blend filters (cleanLpf, ampHpf) apply: the Split page greys them out in the others.
            if (auto* mode = processor.parameters.getParameter(pid::mode))
                mode->setValueNotifyingHost(mode->convertTo0to1((float) pid::modeBlend));
            umbriel::ui::UiModel real(processor);
            umbriel::ui::MainPanel today(real);
            auto* split = today.findControl("splitFreq");
            expect(split != nullptr);
            if (split != nullptr)
                expect(split->isEnabled() == (pid::find("splitFreq") != nullptr), "splitFreq is live exactly when the registry has it");
            for (const auto* id : { "mode", "blend", "levelLock", "cleanLpf", "ampHpf" })
            {
                auto* control = today.findControl(id);
                expect(control != nullptr, juce::String(id) + " has no main-panel control");
                if (control != nullptr)
                    expect(control->isBound() == (processor.parameters.getParameter(id) != nullptr)
                               && control->isEnabled() == control->isBound(),
                           juce::String(id) + ": a disabled placeholder until the parameter exists, bound once it does");
            }
        }
    }

    void devPanelTests()
    {
        beginTest("The Dev panel has exactly one control per registry parameter; it opens from Settings and has a way back");
        {
            UmbrielProcessor processor;
            auto editor = openEditor(processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            expect(editor->getDevPanel() == nullptr, "the Dev panel is built on first use");
            editor->setDevPanelShown(true);
            auto* dev = editor->getDevPanel();
            expect(dev != nullptr && editor->isDevPanelShown() && !editor->getMainPanel().isVisible());
            expect(editor->getHeader().isDevPanelShown(), "the header knows it shows");
            if (dev == nullptr)
                return;

            std::map<juce::String, int> counts;
            const auto controls = dev->getControls();
            for (auto* control : controls)
            {
                ++counts[control->getParameterId()];
                expect(control->getParameter() == processor.parameters.getParameter(control->getParameterId()),
                       control->getParameterId() + ": Dev panel control bound to the wrong parameter");
            }
            for (const auto& spec : umbriel::params::registry)
                expectEquals(counts[spec.id], 1, juce::String("Dev panel controls for ") + spec.id);
            expectEquals((int) controls.size(), (int) umbriel::params::registry.size(), "Dev panel control count");
            expectEquals((int) counts.size(), (int) umbriel::params::registry.size(), "distinct Dev panel IDs");

            using umbriel::ui::DevPanel;
            expectEquals(DevPanel::groupOf("someParameterNobodyGrouped"), juce::String("Other"));
            expectEquals(DevPanel::groupOf("splitOverlap"), juce::String("Split"));
            expectEquals(DevPanel::groupOf("trueDi"), juce::String("Output"));
            expectEquals(DevPanel::groupOf("compRatio"), juce::String("Comp"));

            editor->setDevPanelShown(false);
            expect(!editor->isDevPanelShown() && editor->getMainPanel().isVisible());

            // 1.0: it is opened from Settings ("Developer panel", ticked while it shows), not from a header key, and
            // the panel has its own way back.
            auto& header = editor->getHeader();
            const auto settingsItem = [&header](bool& ticked)
            {
                auto menu = header.buildSettingsMenu();
                for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                    if (it.getItem().itemID == umbriel::ui::HeaderBar::developerPanel)
                    {
                        ticked = it.getItem().isTicked;
                        return it.getItem().text;
                    }
                return juce::String();
            };
            bool ticked = true;
            expectEquals(settingsItem(ticked), juce::String("Developer panel"), "Settings has the item");
            expect(!ticked, "unticked while the designed editor shows");
            for (auto* child : header.getChildren())
                if (auto* button = dynamic_cast<juce::Button*>(child))
                    expect(!button->getButtonText().containsIgnoreCase("dev"), "no Dev panel key in the header: " + button->getButtonText());
            header.handleSettingsChoice(umbriel::ui::HeaderBar::developerPanel);
            expect(editor->isDevPanelShown() && !editor->getMainPanel().isVisible(), "the Settings item opens it");
            expectEquals(settingsItem(ticked), juce::String("Developer panel"));
            expect(ticked, "ticked while it shows");
            dev = editor->getDevPanel();
            expect(dev != nullptr && dev->getBackKey().isVisible() && !dev->getBackKey().getBounds().isEmpty()
                       && dev->getBackKey().onClick != nullptr,
                   "the panel has its Back key");
            if (dev != nullptr && dev->getBackKey().onClick)
                dev->getBackKey().onClick();
            expect(!editor->isDevPanelShown() && editor->getMainPanel().isVisible(), "Back returns to the designed editor");
            header.handleSettingsChoice(umbriel::ui::HeaderBar::developerPanel);
            header.handleSettingsChoice(umbriel::ui::HeaderBar::developerPanel);
            expect(!editor->isDevPanelShown(), "the Settings item closes it again");
            closeEditor(processor, editor);
        }
    }

    void themeTests()
    {
        beginTest("The theme switch changes the LookAndFeel colours");
        {
            using umbriel::ui::ThemeVariant;
            using umbriel::ui::Token;
            UmbrielProcessor processor;
            auto editor = openEditor(processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            editor->setThemeVariant(ThemeVariant::light);
            const auto& light = umbriel::ui::tokensFor(ThemeVariant::light);
            const auto& dark = umbriel::ui::tokensFor(ThemeVariant::dark);
            auto* knob = editor->getMainPanel().findControl(umbriel::params::compAmount);
            expect(knob != nullptr);
            if (knob == nullptr)
                return;

            const auto background = juce::ResizableWindow::backgroundColourId;
            const auto fill = juce::Slider::rotarySliderFillColourId;
            expect(editor->findColour(background) == light[Token::surface]);
            expect(knob->getSlider().findColour(fill) == light[Token::accent]);

            editor->setThemeVariant(ThemeVariant::dark);
            expect(editor->getThemeVariant() == ThemeVariant::dark);
            expect(editor->findColour(background) == dark[Token::surface], "dark background");
            expect(editor->findColour(background) != light[Token::surface], "the theme must change the background");
            expect(knob->getSlider().findColour(fill) == dark[Token::accent], "controls follow the theme");
            expect(knob->getSlider().findColour(juce::Label::textColourId) == dark[Token::ink]);

            // New editors open in the theme picked last.
            closeEditor(processor, editor);
            editor = openEditor(processor);
            expect(editor != nullptr && editor->getThemeVariant() == ThemeVariant::dark);
            if (editor != nullptr)
                editor->setThemeVariant(ThemeVariant::light);
            closeEditor(processor, editor);
        }
    }

    void slotTests()
    {
        beginTest("A session's missing capture shows Locate..., and locating it loads the capture");
        {
            juce::MemoryBlock blob;
            expect(stateFixtures.getChildFile("session-schema0.bin").loadFileAsData(blob) && blob.getSize() > 8,
                   "precondition: state fixture");
            UmbrielProcessor processor;
            processor.setStateInformation(blob.getData(), (int) blob.getSize());
            expect(processor.getSlotReference(Slot::model).status == umbriel::state::SlotStatus::missing,
                   "precondition: the fixture's capture is missing");

            auto editor = openEditor(processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            auto& capture = editor->getMainPanel().getSlotView(Slot::model);
            expectEquals(capture.getLoadButton().getButtonText(), juce::String("Locate..."));
            expectEquals(capture.getNameLabel().getText(), juce::String("A2.nam"));

            umbriel::ui::UiModel model(processor);
            expect(model.getSlotInfo(Slot::model).state == umbriel::ui::UiModel::SlotState::missing);
            const auto error = model.loadFile(Slot::model, exampleModels.getChildFile("A2.nam"));
            expect(error.isEmpty(), "locating the capture failed: " + error);
            editor->refreshNow();
            expectEquals(capture.getLoadButton().getButtonText(), juce::String("Load..."));
            expectEquals(capture.getNameLabel().getText(), juce::String("A2.nam"));
            expect(model.getSlotInfo(Slot::model).state == umbriel::ui::UiModel::SlotState::loaded);
            expect(editor->getHeader().getQuality().isEnabled(), "an A2 capture enables Full/Lite");
            {
                // The header's Full / Lite mirrors Quality: a click writes the parameter (one gesture) and the Amp + Cab
                // page's bound control follows it.
                auto* qualityParameter = processor.parameters.getParameter(umbriel::params::quality);
                auto* bound = editor->getMainPanel().findControl(umbriel::params::quality);
                expect(qualityParameter != nullptr && bound != nullptr, "precondition: Quality is bound on a page");
                auto& header = editor->getHeader().getQuality();
                expect(header.getNumKeys() == 2 && header.getKey(1).onClick != nullptr, "precondition: Full and Lite keys");
                if (qualityParameter != nullptr && bound != nullptr && header.getNumKeys() == 2)
                {
                    header.getKey(1).onClick();
                    expectEquals(juce::roundToInt(qualityParameter->convertFrom0to1(qualityParameter->getValue())), 1,
                                 "Lite from the header");
                    expectEquals(bound->getCombo().getSelectedItemIndex(), 1, "the page's Quality control follows");
                    expect(header.getKey(1).getToggleState() && !header.getKey(0).getToggleState(), "the header shows Lite");
                    header.getKey(0).onClick();
                    expectEquals(juce::roundToInt(qualityParameter->convertFrom0to1(qualityParameter->getValue())), 0,
                                 "Full again");
                }
            }

            model.clear(Slot::model);
            editor->refreshNow();
            expectEquals(capture.getNameLabel().getText(), juce::String("Empty"));
            expect(!editor->getHeader().getQuality().isEnabled(), "Full/Lite is A2-only");
            closeEditor(processor, editor);
        }
    }


    static std::unique_ptr<UmbrielProcessor> preparedProcessor(const juce::File& storeRoot)
    {
        auto processor = std::make_unique<UmbrielProcessor>();
        processor->getModelStore().setRoot(storeRoot);
        processor->setRateAndBufferSizeDetails(48000.0, 512);
        processor->prepareToPlay(48000.0, 512);
        return processor;
    }

    void slotCardTests()
    {
        using State = umbriel::ui::UiModel::SlotState;
        using umbriel::state::SlotStatus;
        ScratchDir scratch;
        const auto ampFile = scratch.dir.getChildFile("files").getChildFile("Amp.nam");
        ampFile.getParentDirectory().createDirectory();
        const auto original = exampleModels.getChildFile("A2.nam");
        const auto other = exampleModels.getChildFile("wavenet.nam");
        expect(original.copyFileTo(ampFile), "precondition: copy the capture");

        juce::MemoryBlock blob;
        {
            auto first = preparedProcessor(scratch.dir.getChildFile("store-a"));
            expectEquals(first->loadFile(Slot::model, ampFile), juce::String(), "precondition: the capture loads");
            first->getStateInformation(blob);
        }

        beginTest("Slot card: a changed file shows the Changed badge and \"Use this file\" accepts it");
        {
            expect(other.copyFileTo(ampFile), "precondition: replace the file at the saved path");
            auto processor = preparedProcessor(scratch.dir.getChildFile("store-b"));
            processor->setStateInformation(blob.getData(), (int) blob.getSize());
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::changed, "precondition: changed");
            auto editor = openEditor(*processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            auto& card = editor->getMainPanel().getSlotView(Slot::model);
            expect(card.getState() == State::changed && card.isChangedBadgeShown(), "the Changed badge shows");
            expect(card.getActionButton().isVisible(), "the contextual button shows");
            expectEquals(card.getActionButton().getButtonText(), juce::String("Use this file"));
            expectEquals(card.getLoadButton().getButtonText(), juce::String("Locate..."));
            expect(card.getDetailLabel().getText().contains("changed since the session was saved"),
                   card.getDetailLabel().getText());

            editor->getMainPanel().runSlotAction(Slot::model);
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::loaded, "Use this file relinks it");
            expect(card.getState() == State::loaded && !card.isChangedBadgeShown(), "the badge goes away");
            expect(!card.getActionButton().isVisible());
            expectEquals(card.getLoadButton().getButtonText(), juce::String("Load..."));
            closeEditor(*processor, editor);
        }

        beginTest("Slot card: Locate... says when the chosen file isn't the one the session saved");
        {
            auto processor = preparedProcessor(scratch.dir.getChildFile("store-c"));
            processor->setStateInformation(blob.getData(), (int) blob.getSize()); // still changed: Amp.nam is other
            umbriel::ui::UiModel model(*processor);
            expect(model.getSlotInfo(Slot::model).state == State::changed, "precondition: changed");

            const auto copyOfOriginal = scratch.dir.getChildFile("elsewhere").getChildFile("A2 copy.nam");
            copyOfOriginal.getParentDirectory().createDirectory();
            expect(original.copyFileTo(copyOfOriginal));
            expectEquals(model.relink(Slot::model, copyOfOriginal), juce::String());
            auto info = model.getSlotInfo(Slot::model);
            expect(info.state == State::loaded && info.note.isEmpty(), "the session's own file: no note");

            expectEquals(model.relink(Slot::model, other), juce::String());
            info = model.getSlotInfo(Slot::model);
            expect(info.state == State::loaded, "a different file still plays");
            expect(info.note.contains("isn't the file the session was saved with"), "note: " + info.note);

            umbriel::ui::MainPanel panel(model);
            expect(panel.getSlotView(Slot::model).getDetailLabel().getText() == info.note,
                   "the card shows the note");
            expectEquals(model.loadFile(Slot::model, other), juce::String());
            expect(model.getSlotInfo(Slot::model).note.isEmpty(), "loading a file clears the note");
        }

        beginTest("Slot card: Locate... on a session saved before hashes shows no mismatch note");
        {
            // Schema 0 saved only the path, so nothing can say whether the located file is the original.
            const auto oldPath = scratch.dir.getChildFile("files").getChildFile("Old Amp.nam");
            juce::XmlElement xml("UmbrielBass");
            xml.setAttribute("modelPath", oldPath.getFullPathName());
            xml.createNewChildElement("PARAM")->setAttribute("id", umbriel::params::input); // states always had one
            juce::MemoryBlock oldBlob;
            juce::AudioProcessor::copyXmlToBinary(xml, oldBlob);
            auto processor = preparedProcessor(scratch.dir.getChildFile("store-old"));
            processor->setStateInformation(oldBlob.getData(), (int) oldBlob.getSize());
            umbriel::ui::UiModel model(*processor);
            expect(model.getSlotInfo(Slot::model).state == State::missing, "precondition: missing");
            expect(processor->getSlotReference(Slot::model).reference.sha256.isEmpty(), "precondition: no hash");

            const auto located = scratch.dir.getChildFile("elsewhere").getChildFile("Old Amp.nam");
            located.getParentDirectory().createDirectory();
            expect(original.copyFileTo(located));
            expectEquals(model.relink(Slot::model, located), juce::String());
            const auto info = model.getSlotInfo(Slot::model);
            expect(info.state == State::loaded, "the located file plays");
            expect(info.note.isEmpty(), "no hash to compare: no mismatch note, got: " + info.note);
        }

        beginTest("Slot card: the Locate... note goes away when a restore or Reconnect changes the slot");
        {
            auto processor = preparedProcessor(scratch.dir.getChildFile("store-e"));
            processor->setStateInformation(blob.getData(), (int) blob.getSize()); // changed: Amp.nam is other
            umbriel::ui::UiModel model(*processor);
            umbriel::ui::MainPanel panel(model);
            expect(model.getSlotInfo(Slot::model).state == State::changed, "precondition: changed");
            expectEquals(model.relink(Slot::model, other), juce::String());
            expect(model.getSlotInfo(Slot::model).note.isNotEmpty(), "precondition: the mismatch note shows");

            // A host restore behind the editor's back (not through UiModel).
            processor->setStateInformation(blob.getData(), (int) blob.getSize());
            const auto info = model.getSlotInfo(Slot::model);
            expect(info.state == State::changed, "precondition: the restore applied");
            expect(info.note.isEmpty(), "a restore drops the note, got: " + info.note);
            panel.refresh(true);
            const auto shown = panel.getSlotView(Slot::model).getDetailLabel().getText();
            expect(shown == info.detail, "the card shows the status line again, got: " + shown);

            expectEquals(model.relink(Slot::model, other), juce::String());
            expect(model.getSlotInfo(Slot::model).note.isNotEmpty(), "precondition: the note is back");
            model.reconnect(Slot::model);
            expect(model.getSlotInfo(Slot::model).note.isEmpty(), "Reconnect drops the note");
        }

        beginTest("Slot card: a missing file offers Reconnect, which finds it once it's back");
        {
            expect(ampFile.deleteFile(), "precondition: the session's file goes away");
            auto processor = preparedProcessor(scratch.dir.getChildFile("store-d"));
            processor->setStateInformation(blob.getData(), (int) blob.getSize());
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::missing, "precondition: missing");
            auto editor = openEditor(*processor);
            expect(editor != nullptr);
            if (editor == nullptr)
                return;
            auto& card = editor->getMainPanel().getSlotView(Slot::model);
            expect(card.getState() == State::missing);
            expect(card.getActionButton().isVisible());
            expectEquals(card.getActionButton().getButtonText(), juce::String("Reconnect"));
            expectEquals(card.getLoadButton().getButtonText(), juce::String("Locate..."));
            editor->getMainPanel().runSlotAction(Slot::model);
            expect(card.getState() == State::missing, "still missing while the file is away");

            expect(original.copyFileTo(ampFile), "the drive is back");
            editor->getMainPanel().runSlotAction(Slot::model);
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::loaded, "Reconnect resolves it");
            expect(card.getState() == State::loaded && !card.getActionButton().isVisible());
            closeEditor(*processor, editor);
        }
    }

    void eqOrderTests()
    {
        beginTest("EQ controls read Bass, Low-mid, LM freq, High-mid, HM freq, Treble");
        UmbrielProcessor processor;
        auto editor = openEditor(processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        namespace pid = umbriel::params;
        const juce::StringArray expected { pid::eqBass, pid::eqLowMid, pid::eqLowMidFreq,
                                           pid::eqHighMid, pid::eqHighMidFreq, pid::eqTreble };
        auto& panel = editor->getMainPanel();
        std::vector<std::pair<juce::Point<int>, juce::String>> placed;
        for (const auto& id : expected)
            if (auto* control = panel.findControl(id))
                placed.push_back({ panel.getLocalArea(control, control->getLocalBounds()).getPosition(), id });
        expectEquals((int) placed.size(), expected.size(), "precondition: every EQ control exists");
        std::stable_sort(placed.begin(), placed.end(), [](const auto& a, const auto& b)
                         { return std::make_pair(a.first.y, a.first.x) < std::make_pair(b.first.y, b.first.x); });
        juce::StringArray readingOrder;
        for (const auto& [position, id] : placed)
            readingOrder.add(id);
        expectEquals(readingOrder.joinIntoString(", "), expected.joinIntoString(", "));
        closeEditor(processor, editor);
    }

    void settingsFileTests()
    {
        using umbriel::ui::ThemeVariant;
        using umbriel::ui::UiSettings;
        using umbriel::ui::UiSettingsData;

        beginTest("UI settings file: round trip");
        {
            ScratchDir scratch;
            UiSettings settings(scratch.dir.getChildFile("nested"));
            expect(settings.load() == UiSettingsData {}, "no file reads as defaults");
            const UiSettingsData data { ThemeVariant::dark, 1452 };
            expect(settings.save(data), "save");
            expect(settings.getFile().existsAsFile());
            const auto back = settings.load();
            expect(back.theme == ThemeVariant::dark, "theme survives");
            expectEquals(back.editorWidth, 1452, "width survives");
            expectEquals(settings.getFile().getFileName(), juce::String("ui-settings.xml"));
            expect(UiSettings::defaultDirectory() != juce::File(), "precondition");
        }

        beginTest("UI settings file: damaged or foreign files read as defaults");
        {
            ScratchDir scratch;
            UiSettings settings(scratch.dir);
            // N3: dark is the default, so the damaged files name the other theme.
            for (const auto* text : { "", "not xml at all", "<UMBRIEL_UI_SETTINGS theme=\"light\" editorWidth=",
                                      "<OTHER theme=\"light\" editorWidth=\"1400\"/>",
                                      "<UMBRIEL_UI_SETTINGS theme=\"purple\" editorWidth=\"-5\"/>",
                                      "<UMBRIEL_UI_SETTINGS editorWidth=\"999999999\"/>" })
            {
                expect(settings.getFile().replaceWithText(text));
                const auto data = settings.load();
                expect(data.theme == ThemeVariant::dark && data.editorWidth == 0,
                       juce::String("defaults for: ") + text);
            }
            expect(settings.save({ ThemeVariant::light, 1300 }), "a damaged file is simply replaced");
            expect(settings.load().theme == ThemeVariant::light);
        }

        beginTest("UI settings file: a failed write leaves the old file intact and no stray files");
        {
            ScratchDir scratch;
            UiSettings settings(scratch.dir);
            expect(settings.save({ ThemeVariant::dark, 1300 }));
            juce::MemoryBlock before;
            expect(settings.getFile().loadFileAsData(before));

            settings.simulateFailedReplaceForTesting(true);
            expect(!settings.save({ ThemeVariant::light, 900 }), "the simulated failure is reported");
            juce::MemoryBlock after;
            expect(settings.getFile().loadFileAsData(after));
            expect(after == before, "the settings file is byte-for-byte unchanged");
            juce::Array<juce::File> leftovers;
            scratch.dir.findChildFiles(leftovers, juce::File::findFilesAndDirectories, false, "*");
            expectEquals(leftovers.size(), 1, "only the settings file is left (no temporary files)");

            settings.simulateFailedReplaceForTesting(false);
            expect(settings.save({ ThemeVariant::light, 900 }));
            expectEquals(settings.load().editorWidth, 900);
            juce::Array<juce::File> files;
            scratch.dir.findChildFiles(files, juce::File::findFilesAndDirectories, false, "*");
            expectEquals(files.size(), 1, "a successful save leaves only the settings file");
        }
    }

    void settingsPersistenceTests()
    {
        using umbriel::ui::ThemeVariant;
        beginTest("Theme and editor size persist in the UI settings file, per instance, and never touch the session");
        UmbrielProcessor first, second;
        juce::MemoryBlock stateBefore;
        first.getStateInformation(stateBefore);

        auto editor = openEditor(first);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        editor->setThemeVariant(ThemeVariant::light); // N3: not the default (dark), so it's provably saved
        editor->setSizeConstrained(1000, 536);
        const int firstWidth = editor->getWidth();
        closeEditor(first, editor);

        juce::MemoryBlock stateAfter;
        first.getStateInformation(stateAfter);
        expect(stateAfter == stateBefore, "theme and size must not change the session");

        const auto saved = umbriel::ui::UiSettings(umbriel::ui::UiSettings::defaultDirectory()).load();
        expect(saved.theme == ThemeVariant::light, "the theme is in the settings file");
        expectEquals(saved.editorWidth, firstWidth, "the size is in the settings file");

        editor = openEditor(second);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        expectEquals(editor->getWidth(), firstWidth, "a new instance opens at the last saved size");
        expect(editor->getThemeVariant() == ThemeVariant::light, "and in the saved theme");
        editor->setSizeConstrained(1600, 857);
        const int secondWidth = editor->getWidth();
        expect(secondWidth != firstWidth, "precondition: a different size");
        closeEditor(second, editor);

        editor = openEditor(first);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        expectEquals(editor->getWidth(), firstWidth, "an instance reopens at its own size");
        editor->setThemeVariant(ThemeVariant::dark);
        closeEditor(first, editor);
    }

    void settingsMergeTests()
    {
        using umbriel::ui::ThemeVariant;
        beginTest("UI settings: two open editors save only what each changed, never each other's changes");
        {
            const umbriel::ui::UiSettings file(umbriel::ui::UiSettings::defaultDirectory());
            expect(file.save({ ThemeVariant::light, UmbrielEditor::baseWidth }), "precondition: a known file");
            UmbrielProcessor a, b;
            auto editorA = openEditor(a);
            auto editorB = openEditor(b);
            expect(editorA != nullptr && editorB != nullptr);
            if (editorA == nullptr || editorB == nullptr)
                return;
            // Both at the saved size (a processor at a reused address could otherwise reopen at an old size).
            editorA->setSizeConstrained(UmbrielEditor::baseWidth, UmbrielEditor::baseHeight);
            editorB->setSizeConstrained(UmbrielEditor::baseWidth, UmbrielEditor::baseHeight);
            expectEquals(editorB->getWidth(), (int) UmbrielEditor::baseWidth, "precondition: B at the saved size");

            editorB->setThemeVariant(ThemeVariant::dark); // saved at once
            expect(file.load().theme == ThemeVariant::dark, "precondition: B saved its theme");
            editorA->setSizeConstrained(1000, 536);
            const int widthA = editorA->getWidth();
            expect(widthA != UmbrielEditor::baseWidth, "precondition: A has a new size");
            closeEditor(a, editorA);
            auto saved = file.load();
            expect(saved.theme == ThemeVariant::dark, "closing A (which changed only its size) kept B's theme");
            expectEquals(saved.editorWidth, widthA, "A's size is saved");

            closeEditor(b, editorB);
            saved = file.load();
            expect(saved.theme == ThemeVariant::dark, "B's theme stays");
            expectEquals(saved.editorWidth, widthA, "closing B (which changed only its theme) kept A's size");
        }
    }

    void resizeTests()
    {
        beginTest("Resizing keeps the aspect ratio, the limits and every control inside the editor");
        UmbrielProcessor processor;
        auto editor = openEditor(processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        const double aspect = (double) UmbrielEditor::baseWidth / UmbrielEditor::baseHeight;
        const int minWidth = juce::roundToInt(UmbrielEditor::baseWidth * UmbrielEditor::minScale);
        const int maxWidth = juce::roundToInt(UmbrielEditor::baseWidth * UmbrielEditor::maxScale);
        for (auto [w, h] : { std::pair { 2000, 500 }, std::pair { 100, 100 }, std::pair { 5000, 5000 },
                             std::pair { 1512, 810 }, std::pair { 1210, 648 }, std::pair { 908, 3000 } })
        {
            editor->setSizeConstrained(w, h);
            const auto label = juce::String(w) + "x" + juce::String(h) + " -> " + juce::String(editor->getWidth()) + "x"
                             + juce::String(editor->getHeight());
            expectWithinAbsoluteError((double) editor->getWidth() / editor->getHeight(), aspect, 0.01, label + ": aspect");
            expect(editor->getWidth() >= minWidth - 1 && editor->getWidth() <= maxWidth + 1, label + ": limits");
            expectWithinAbsoluteError(editor->getUiScale(), (float) editor->getWidth() / UmbrielEditor::baseWidth,
                                      0.01f, label + ": scale");

            const auto bounds = editor->getLocalBounds().expanded(1);
            int checked = 0;
            // N3: one page shows at a time, so every station's page is opened in turn (the window's controls each time).
            for (auto station : umbriel::ui::allStations)
            {
                editor->getMainPanel().selectStation(station);
                for (auto* control : editor->getMainPanel().getControls())
                {
                    if (!control->isShowing() && !control->getParentComponent()->isVisible())
                        continue;
                    const auto area = editor->getLocalArea(control, control->getLocalBounds());
                    expect(bounds.contains(area), label + ": " + control->getParameterId() + " is outside the editor ("
                                                      + umbriel::ui::stationName(station) + " page)");
                    ++checked;
                }
            }
            expectGreaterThan(checked, 40, "precondition: controls were checked");
            editor->getMainPanel().selectStation(umbriel::ui::Station::input);
        }

        // Text must be drawn as vectors at any scale: nothing in the editor caches itself as a bitmap.
        std::function<int(juce::Component&)> cached = [&](juce::Component& c)
        {
            int n = c.getCachedComponentImage() != nullptr ? 1 : 0;
            for (auto* child : c.getChildren())
                n += cached(*child);
            return n;
        };
        expectEquals(cached(*editor), 0, "no component is rendered through a cached bitmap");
        closeEditor(processor, editor);
    }

    void embedToggleTests()
    {
        beginTest("Settings: \"Embed my capture files in sessions\" drives the processor's embedding flag");
        UmbrielProcessor processor;
        auto editor = openEditor(processor);
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        auto& header = editor->getHeader();
        const auto findItem = [&header](int id, bool& ticked, juce::String& text)
        {
            auto menu = header.buildSettingsMenu();
            for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                if (it.getItem().itemID == id)
                {
                    ticked = it.getItem().isTicked;
                    text = it.getItem().text;
                    return true;
                }
            return false;
        };
        bool ticked = true;
        juce::String text;
        expect(!processor.getEmbedModelsInSession(), "precondition: off by default");
        expect(findItem(umbriel::ui::HeaderBar::embedModels, ticked, text), "the menu has the embed item");
        expectEquals(text, juce::String("Embed my capture files in sessions"));
        expect(!ticked, "unticked while off");
        bool noteTicked = false;
        juce::String note;
        expect(findItem(99, noteTicked, note) && note.contains("TONE3000"), "the menu says TONE3000 files never embed");

        header.handleSettingsChoice(umbriel::ui::HeaderBar::embedModels);
        expect(processor.getEmbedModelsInSession(), "choosing it turns embedding on");
        expect(findItem(umbriel::ui::HeaderBar::embedModels, ticked, text) && ticked, "ticked while on");
        header.handleSettingsChoice(umbriel::ui::HeaderBar::embedModels);
        expect(!processor.getEmbedModelsInSession(), "choosing it again turns it off");
        closeEditor(processor, editor);
    }
};

UiTests uiTests;
} // namespace
