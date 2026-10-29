// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Native UI foundation (N18): the real editor on the real processor, created headless (and briefly on screen for the
// timer lifecycle): open/close cycling, every main-panel control bound to the parameter its ID names, placeholders
// for absent IDs, the generated Dev panel's completeness, the theme switch, the missing-file "Locate..." path.

#include <map>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"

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
};

class UiTests : public juce::UnitTest
{
public:
    UiTests() : juce::UnitTest("Native UI", "Ui") {}

    void runTest() override
    {
        openCloseTests();
        timerLifecycleTests();
        bindingTests();
        placeholderTests();
        devPanelTests();
        themeTests();
        slotTests();
    }

private:
    void openCloseTests()
    {
        beginTest("Editor opens and closes 100 times on the real processor without leaking listeners");
        {
            UmbrielProcessor processor;
            const int desktopComponents = juce::Desktop::getInstance().getNumComponents();
            int opened = 0;
            for (int i = 0; i < 100; ++i)
            {
                auto editor = openEditor(processor);
                expect(editor != nullptr, "createEditor must return an UmbrielEditor");
                if (editor == nullptr)
                    break;
                ++opened;
                expect(processor.getActiveEditor() == editor.get());
                editor->refreshNow();
                if (i % 10 == 0)
                {
                    editor->setDevPanelShown(true);
                    editor->refreshNow();
                    editor->setDevPanelShown(false);
                }
                if (i % 25 == 0)
                    editor->getMainPanel().toggleDrawer(i % editor->getMainPanel().getNumDrawers());
                closeEditor(processor, editor);
                expect(processor.getActiveEditor() == nullptr);
            }
            expectEquals(opened, 100);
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
            auto controls = editor->getMainPanel().getControls();
            controls.push_back(&editor->getHeader().getQuality());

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
            // Every parameter that exists today has a home on the main panel (header included).
            expectGreaterOrEqual(bound, (int) umbriel::params::registry.size(),
                                 "precondition: the panel bound every registry parameter");
            for (const auto& spec : umbriel::params::registry)
                expect(seen.contains(spec.id), juce::String(spec.id) + " has no control on the main panel");

            namespace ids = umbriel::ui::ids;
            for (const auto* id : { ids::splitFreq, ids::splitSlope, ids::splitOverlap, ids::cleanLevel, ids::ampLevel,
                                    ids::lowGlue, ids::drive, ids::grunt, ids::attack, ids::cabPlacement, ids::fizzAuto,
                                    ids::fizzFreq, ids::trueDi, ids::mode, ids::blend })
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
                                          if (id == "splitFreq")
                                              return future.splitFreq;
                                          if (id == "trueDi")
                                              return future.trueDi;
                                          return processor.parameters.getParameter(id);
                                      });
            umbriel::ui::MainPanel after(with);
            for (auto [id, parameter] : { std::pair<const char*, juce::RangedAudioParameter*> { "splitFreq", future.splitFreq },
                                          { "trueDi", future.trueDi } })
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

            // Without the injected lookup, the contract IDs are placeholders exactly while the registry lacks them.
            umbriel::ui::UiModel real(processor);
            umbriel::ui::MainPanel today(real);
            auto* split = today.findControl("splitFreq");
            expect(split != nullptr);
            if (split != nullptr)
                expect(split->isEnabled() == (pid::find("splitFreq") != nullptr), "splitFreq is live exactly when the registry has it");
        }
    }

    void devPanelTests()
    {
        beginTest("The Dev panel has exactly one control per registry parameter");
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
            expect(editor->getHeader().getDevPanelButton().getToggleState(), "the header toggle shows the state");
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

            model.clear(Slot::model);
            editor->refreshNow();
            expectEquals(capture.getNameLabel().getText(), juce::String("Empty"));
            expect(!editor->getHeader().getQuality().isEnabled(), "Full/Lite is A2-only");
            closeEditor(processor, editor);
        }
    }

};

UiTests uiTests;
} // namespace
