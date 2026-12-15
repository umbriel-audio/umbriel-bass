// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The N3 editor structure (U2) on the real processor: every station and chip opens its page (only one page shows, the
// < > keys walk the chain, the choice is editor-only and never in the session); Tab follows the signal and the tabs
// have descriptive accessible names; the chain row's mirrors move their parameter with one host gesture per drag,
// click or key and follow automation, and none is a BoundControl; no "+" keys or grips exist in 1.0; every BoundControl
// in the editor is one getControls() reports (hidden pages included), the tuner's Mute and A4 among them; a missing
// capture shows the warning look; the footer reads the readouts; nothing on the row or the pages runs a timer while
// hidden.

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

#include "PluginEditor.h"
#include "analysis/Tuner.h"
#include "PluginProcessor.h"
#include "ui/MainPanel.h"
#include "ui/UiSettings.h"
#include "ui/pages/Pages.h"

namespace
{
using umbriel::ui::BoundControl;
using umbriel::ui::MainPanel;
using umbriel::ui::Station;
using umbriel::ui::UiModel;
using Slot = UmbrielProcessor::Slot;
namespace pid = umbriel::params;

const juce::File stateFixtures { UMBRIEL_STATE_FIXTURES };

struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-chainrow-test-" + juce::Uuid().toString());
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

juce::MouseEvent mouseAt(juce::Component& c, juce::Point<float> local, juce::Time downTime, int heldMs = 0)
{
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto eventTime = downTime + juce::RelativeTime::milliseconds(heldMs);
    return juce::MouseEvent(source, local, juce::ModifierKeys::leftButtonModifier, juce::MouseInputSource::defaultPressure,
                            0.0f, 0.0f, 0.0f, 0.0f, &c, &c, eventTime, local, downTime, 1, false);
}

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

template <typename Fn>
void visitTree(juce::Component& root, Fn&& fn)
{
    fn(root);
    for (auto* child : root.getChildren())
        visitTree(*child, fn);
}

juce::MemoryBlock stateOf(UmbrielProcessor& processor)
{
    juce::MemoryBlock block;
    processor.getStateInformation(block);
    return block;
}

// Editor shots only (writeEditorShots): a deterministic bass-like riff at 48 kHz, so the displays have something to
// show. Plucked notes: ten harmonics, the higher ones dying faster, a 3 ms attack and a short pick click, peaks near
// -8 dBFS. One loop is 3 s (the history graphs' span) and ends on A1 played twice, so the tuner reads A at a shot.
class BassRiff
{
public:
    static constexpr double sampleRate = 48000.0;
    static constexpr int loopSamples = 144000; // 3 s

    void fill(float* out, int n)
    {
        for (int i = 0; i < n; ++i)
            out[i] = next();
    }

private:
    float next()
    {
        static constexpr std::array<double, 9> hz { 41.20, 41.20, 49.00, 55.00, 55.00, 65.41, 73.42, 55.00, 55.00 };
        static constexpr std::array<int, 9> lengths { 14400, 14400, 14400, 14400, 14400, 14400, 14400, 28800, 14400 };
        if (inNote >= lengths[note])
        {
            note = (note + 1) % hz.size();
            inNote = 0;
        }
        const double t = inNote++ / sampleRate;
        const double attack = juce::jmin(1.0, t / 0.003);
        double s = 0.0;
        for (int h = 1; h <= 10; ++h)
            s += std::pow((double) h, -1.1) * std::exp(-t * (1.2 + 0.9 * h))
                 * std::sin(2.0 * juce::MathConstants<double>::pi * h * hz[note] * t);
        noise = noise * 1664525u + 1013904223u;
        const double click = t < 0.008 ? 0.15 * (1.0 - t / 0.008) * ((double) (noise >> 8) / 8388608.0 - 1.0) : 0.0;
        return (float) (0.2 * attack * s + click * 0.3);
    }

    size_t note = 0;
    int inNote = 0;
    std::uint32_t noise = 12345u;
};

class ChainRowTests : public juce::UnitTest
{
public:
    ChainRowTests() : juce::UnitTest("N3 chain row and pages", "ChainRow") {}

    void runTest() override
    {
        ScratchDir settingsDir;
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting(settingsDir.dir);
        pagesOpen();
        keyboardAndNames();
        mirrors();
        noOneDotXAffordances();
        toggleKeysReadTheirState();
        bindingIncludesHiddenPages();
        warningForMissingCapture();
        footerReadouts();
        pageWellFits();
        tabJoinsPage();
        lanesFollowWhatPlays();
        tunerNoteFits();
        stationMemoryDiesWithTheProcessor();
        timersStopWhenHidden();
        writeEditorShots();
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting({});
    }

private:
    int visiblePages(MainPanel& panel)
    {
        int n = 0;
        for (auto s : umbriel::ui::allStations)
            n += panel.getPageHost().getPage(s).isVisible() ? 1 : 0;
        return n;
    }

    void pagesOpen()
    {
        beginTest("Every station and chip opens its page, only one page shows, < > walk the chain, never in the session");
        UmbrielProcessor processor;
        UiModel model(processor);
        MainPanel panel(model);
        panel.setBounds(0, 0, MainPanel::preferredWidth, MainPanel::preferredHeight);
        auto& row = panel.getChainRow();
        auto& host = panel.getPageHost();
        expect(host.getSelected() == Station::input, "a new processor's editor opens on Input");
        expectEquals(visiblePages(panel), 1, "one page shows");
        const auto before = stateOf(processor);

        for (auto s : umbriel::ui::allStations)
        {
            auto& tab = row.getTab(s);
            expect(tab.onClick != nullptr, "precondition: the tab is clickable");
            tab.onClick();
            const auto name = umbriel::ui::stationName(s);
            expect(host.getSelected() == s, name + ": its click selects it");
            expect(host.getPage(s).isVisible(), name + ": its page shows");
            expectEquals(visiblePages(panel), 1, name + ": and only its page");
            expect(host.getPage(s).getWidth() > 0, name + ": the page is laid out");
            for (auto other : umbriel::ui::allStations)
                expect(row.getTab(other).getToggleState() == (other == s), name + ": only its tab is checked");
        }
        expect(stateOf(processor) == before, "selecting pages never touches the session");

        // < > walk the chain; the ends have no key past them.
        host.select(Station::input);
        expect(!host.getPreviousKey().isVisible() && host.getNextKey().isVisible(), "Input: only the next key");
        for (size_t i = 1; i < std::size(umbriel::ui::allStations); ++i)
        {
            host.getNextKey().onClick();
            expect(host.getSelected() == umbriel::ui::allStations[i], "> walks to " + umbriel::ui::stationName(umbriel::ui::allStations[i]));
            expect(row.getTab(umbriel::ui::allStations[i]).getToggleState(), "the chain row follows");
        }
        expect(host.getPreviousKey().isVisible() && !host.getNextKey().isVisible(), "Output: only the previous key");
        host.getPreviousKey().onClick();
        expect(host.getSelected() == Station::translate, "< walks back");

        // Editor-only memory: another editor of this processor opens on the last page; another processor on Input.
        host.select(Station::eq);
        MainPanel again(model);
        expect(again.getPageHost().getSelected() == Station::eq, "the next editor of this processor opens on EQ");
        UmbrielProcessor other;
        UiModel otherModel(other);
        MainPanel fresh(otherModel);
        expect(fresh.getPageHost().getSelected() == Station::input, "another processor's editor opens on Input");
    }

    void stationMemoryDiesWithTheProcessor()
    {
        beginTest("The remembered page dies with its processor: a new one in the same memory opens on Input");
        // Same storage on purpose: the new instance sits where the deleted one was, as a host's allocator may place it.
        auto storage = std::make_unique<std::optional<UmbrielProcessor>>();
        auto& slot = *storage;
        slot.emplace();
        const void* firstAddress = &*slot;
        {
            UiModel model(*slot);
            MainPanel panel(model);
            panel.getPageHost().select(Station::output);
        }
        {
            UiModel model(*slot);
            MainPanel panel(model);
            expect(panel.getPageHost().getSelected() == Station::output, "precondition: the same instance remembers Output");
        }
        slot.reset();
        slot.emplace();
        expect(&*slot == firstAddress, "precondition: the new instance reuses the old one's address");
        UiModel model(*slot);
        MainPanel panel(model);
        expect(panel.getPageHost().getSelected() == Station::input, "a new instance opens on Input");
        expect(panel.getPageHost().getPage(Station::input).isVisible(), "with the Input page showing");
    }

    void keyboardAndNames()
    {
        beginTest("Keyboard: Tab follows the signal through the stations to the open page; tabs have descriptive names");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr && editor->getPeer() != nullptr, "precondition: the editor is in a window");
        if (editor == nullptr)
            return;
        auto& panel = editor->getMainPanel();
        auto& row = panel.getChainRow();
        panel.selectStation(Station::comp);
        editor->refreshNow();

        juce::KeyboardFocusTraverser traverser;
        const auto order = traverser.getAllComponents(editor);
        const auto indexOf = [&order](juce::Component* c)
        {
            const auto it = std::find(order.begin(), order.end(), c);
            return it == order.end() ? -1 : (int) (it - order.begin());
        };
        int previous = indexOf(&editor->getHeader().getSettingsButton());
        expect(previous >= 0, "precondition: the header is reachable");
        expect(indexOf(&panel.getHero().getListenButton(UiModel::ListenMode::soloClean)) > previous, "the window after the header");
        previous = juce::jmax(previous, indexOf(&panel.getHero().getTunerMute().getFocusTarget()));
        for (auto s : umbriel::ui::allStations)
        {
            const int index = indexOf(&row.getTab(s));
            expect(index > previous, umbriel::ui::stationName(s) + " is reached in signal order");
            previous = index;
        }
        // The open page's controls come after the row; a hidden page's can't be reached, nor can the open page's while
        // they are hidden (folded under MORE, or a choice the page shows as keys: its keys are reached instead).
        int pageControls = 0, choiceKeys = 0;
        for (auto* control : panel.getControls())
        {
            if (!control->isEnabled())
                continue;
            const bool onShownPage = panel.getPageHost().getPage(Station::comp).isParentOf(control);
            const int index = indexOf(&control->getFocusTarget());
            if (onShownPage && control->isShowing())
            {
                ++pageControls;
                expect(index > previous, control->getParameterId() + ": the open page comes after the row");
            }
            else if (onShownPage)
            {
                expect(index < 0, control->getParameterId() + ": hidden on the open page, so it can't be reached with Tab");
                if (auto* keys = dynamic_cast<umbriel::ui::ChoiceKeys*>(control->getParentComponent()); keys != nullptr)
                    for (int k = 0; k < keys->getNumKeys(); ++k, ++choiceKeys)
                        expect(indexOf(&keys->getKey(k)) > previous,
                               control->getParameterId() + ": its keys come after the row");
            }
            else if (!panel.getHero().isParentOf(control))
            {
                expect(index < 0, control->getParameterId() + ": a hidden page's control can't be reached with Tab");
            }
        }
        expectGreaterThan(pageControls, 3, "precondition: the Comp page's controls were checked");
        expectGreaterThan(choiceKeys, 1, "precondition: the Comp page's Style keys were checked");
        // MORE open: the folded controls are reached after the row too.
        if (auto* comp = dynamic_cast<umbriel::ui::StationPage*>(&panel.getPageHost().getPage(Station::comp)))
        {
            comp->setMoreOpen(true);
            const auto withMore = traverser.getAllComponents(editor);
            const auto at = [&withMore](juce::Component* c)
            {
                const auto it = std::find(withMore.begin(), withMore.end(), c);
                return it == withMore.end() ? -1 : (int) (it - withMore.begin());
            };
            const int rowEnd = at(&row.getTab(Station::output));
            expect(rowEnd >= 0, "precondition: the row is reachable");
            int folded = 0;
            for (const auto& id : comp->getMoreIds())
                if (auto* control = comp->findControl(id); control != nullptr && control->isEnabled())
                {
                    expect(at(&control->getFocusTarget()) > rowEnd, id + ": under MORE, reached after the row once MORE is open");
                    ++folded;
                }
            expectGreaterThan(folded, 5, "precondition: the Comp page's MORE controls were checked");
            comp->setMoreOpen(false);
        }
        else
            expect(false, "precondition: the Comp page is a StationPage");

        // Return on a tab opens its page.
        expect(row.getTab(Station::output).keyPressed(juce::KeyPress(juce::KeyPress::returnKey)), "Return is handled");
        expect(panel.getPageHost().getSelected() == Station::output, "Return opens the Output page");
        expect(row.getTab(Station::split).keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)), "Space is handled");
        expect(panel.getPageHost().getSelected() == Station::split, "Space opens the Split page");

        // Names say what the station shows.
        auto* amount = processor.parameters.getParameter(pid::compAmount);
        auto* compOn = processor.parameters.getParameter(pid::compOn);
        expect(amount != nullptr && compOn != nullptr, "precondition: Comp parameters");
        if (amount == nullptr || compOn == nullptr)
            return;
        compOn->setValueNotifyingHost(1.0f);
        amount->setValueNotifyingHost(amount->convertTo0to1(6.0f));
        editor->refreshNow();
        const auto compName = row.getTab(Station::comp).getTitle();
        logMessage("  Comp chip: \"" + compName + "\"");
        expect(compName.startsWith("Comp, on, 6.0 dB") && compName.contains("GR"), "Comp's name: " + compName);
        compOn->setValueNotifyingHost(0.0f);
        editor->refreshNow();
        expect(row.getTab(Station::comp).getTitle().startsWith("Comp, off"), "and follows the parameter");
        for (auto s : umbriel::ui::allStations)
        {
            auto* handler = row.getTab(s).getAccessibilityHandler();
            expect(handler != nullptr, "precondition: accessibility");
            if (handler == nullptr)
                continue;
            expect(handler->getTitle().startsWith(umbriel::ui::stationName(s) + ","),
                   umbriel::ui::stationName(s) + ": its name leads: " + handler->getTitle());
            expect(handler->getDescription().contains("page"), "says it opens a page");
            expect(row.getTab(s).getWantsKeyboardFocus(), "takes keyboard focus");
        }
        expect(row.getTab(Station::translate).getTitle().contains("%"), "Translate names its amount");
    }

    void mirrors()
    {
        beginTest("Mirrors move their parameter with one gesture per drag, click or key, follow automation, and aren't "
                  "BoundControls");
        UmbrielProcessor processor;
        GestureCounter gestures;
        processor.addListener(&gestures);
        {
            UiModel model(processor);
            MainPanel panel(model);
            panel.setBounds(0, 0, MainPanel::preferredWidth, MainPanel::preferredHeight);
            auto& row = panel.getChainRow();
            for (auto* mirror : row.getMirrors())
            {
                expect(dynamic_cast<BoundControl*>(mirror) == nullptr, mirror->getTitle() + " is a mirror, not a BoundControl");
                visitTree(*mirror, [&](juce::Component& c)
                          { expect(dynamic_cast<BoundControl*>(&c) == nullptr, "no BoundControl inside a mirror"); });
            }

            // A knob: one drag, one gesture; it moves the parameter up.
            auto& drive = row.getDrive();
            auto* driveParameter = processor.parameters.getParameter(pid::drive);
            expect(drive.isBound() && driveParameter != nullptr && drive.getWidth() > 0, "precondition: Drive mirror");
            const float start = model.getValue(pid::drive);
            gestures.begins = gestures.ends = 0;
            const auto down = juce::Time::getCurrentTime();
            const auto centre = drive.getLocalBounds().getCentre().toFloat();
            drive.mouseDown(mouseAt(drive, centre, down));
            drive.mouseDrag(mouseAt(drive, centre.translated(0.0f, -20.0f), down, 20));
            drive.mouseDrag(mouseAt(drive, centre.translated(0.0f, -40.0f), down, 40));
            drive.mouseUp(mouseAt(drive, centre.translated(0.0f, -40.0f), down, 60));
            expectEquals(gestures.begins, 1, "one gesture begins for the drag");
            expectEquals(gestures.ends, 1, "and ends on release");
            const float moved = model.getValue(pid::drive);
            expectGreaterThan(moved, start + 1.0f, "dragging up raises Drive");
            expectWithinAbsoluteError(driveParameter->getValue() - driveParameter->convertTo0to1(start),
                                      40.0f / umbriel::ui::MirrorKnob::dragPixels, 0.02f, "by its travel");
            // The page's bound control shows the same value.
            if (auto* bound = panel.findControl(pid::drive))
                expectWithinAbsoluteError((float) bound->getSlider().getValue(), moved, 0.05f, "the page's Drive follows");
            else
                expect(false, "precondition: the page has the Drive control");
            // Automation moves the mirror.
            driveParameter->setValueNotifyingHost(driveParameter->convertTo0to1(-6.0f));
            expectWithinAbsoluteError(drive.getValue(), -6.0f, 0.05f, "automation moves the mirror");
            // A key: one gesture each.
            gestures.begins = gestures.ends = 0;
            expect(drive.keyPressed(juce::KeyPress(juce::KeyPress::upKey)), "Up is handled");
            expectEquals(gestures.begins, 1, "one gesture per key");
            expectEquals(gestures.ends, 1);
            expectGreaterThan(model.getValue(pid::drive), -6.0f, "Up raises it");

            // A key mirror: each click flips the parameter in one gesture; automation lights it.
            auto& lamp = row.getCompLamp();
            const bool wasOn = model.getValue(pid::compOn) > 0.5f;
            gestures.begins = gestures.ends = 0;
            lamp.flip(); // a click's action (triggerClick goes through the message loop)
            expect((model.getValue(pid::compOn) > 0.5f) != wasOn, "the Comp lamp flips Comp");
            expectEquals(gestures.begins, 1, "in one gesture");
            expectEquals(gestures.ends, 1);
            processor.parameters.getParameter(pid::compOn)->setValueNotifyingHost(wasOn ? 1.0f : 0.0f);
            expect(lamp.getToggleState() == wasOn, "automation sets the lamp");

            // Mode keys: Blend swaps the Split knob for the Blend knob (Split does nothing in Blend).
            auto& modes = row.getModeKeys();
            expectEquals(modes.getNumKeys(), 4, "Split / Blend / Amp / DI");
            modes.getKey(pid::modeBlend).onClick();
            expectEquals(juce::roundToInt(model.getValue(pid::mode)), pid::modeBlend, "the Blend key sets Blend mode");
            expect(row.getBlend().isVisible() && !row.getSplit().isVisible(), "Blend mode: the Blend knob");
            processor.parameters.getParameter(pid::mode)->setValueNotifyingHost(
                processor.parameters.getParameter(pid::mode)->convertTo0to1((float) pid::modeSplit));
            expect(!row.getBlend().isVisible() && row.getSplit().isVisible(), "automation back to Split: the Split knob");
        }
        processor.removeListener(&gestures);
    }

    void noOneDotXAffordances()
    {
        beginTest("1.0 has no \"+\" add-effect keys, no drag grips and no amp-lane slot");
        UmbrielProcessor processor;
        UiModel model(processor);
        MainPanel panel(model);
        int buttons = 0;
        visitTree(panel, [&](juce::Component& c)
                  {
                      if (auto* button = dynamic_cast<juce::Button*>(&c))
                      {
                          ++buttons;
                          const auto text = button->getButtonText().trim();
                          expect(text != "+" && !text.startsWith("+ "), "a \"+\" key: " + button->getTitle());
                      }
                      const auto words = (c.getTitle() + " " + c.getName() + " " + c.getComponentID()).toLowerCase();
                      expect(!words.contains("grip") && !words.contains("add effect") && !words.contains("empty slot"),
                             "a 1.x affordance: " + words);
                  });
        expectGreaterThan(buttons, 20, "precondition: the walk found the keys");
    }

    // Review finding: every toggle's key used to read "On" whatever its state (only the lamp showed it), so Mute, Gate,
    // Safe DI, True DI, the tuner's Mute and the page heads read ON while off.
    void toggleKeysReadTheirState()
    {
        beginTest("A toggle that is off never reads \"On\": every on/off key's text follows its state, the lamp too, and "
                  "screen readers get the parameter's name and On / Off");
        UmbrielProcessor processor;
        WindowedEditor host(processor); // on the desktop: accessibility handlers need a window
        if (host.editor == nullptr)
            return expect(false, "precondition: the editor opens");
        auto& panel = host.editor->getMainPanel();

        std::vector<BoundControl*> toggles;
        for (auto* control : panel.getControls())
            if (control->isBound() && control->getShape() == BoundControl::Shape::toggle)
                toggles.push_back(control);
        juce::StringArray ids;
        for (auto* control : toggles)
            ids.add(control->getParameterId());
        for (const char* id : { pid::outputMute, pid::gateOn, pid::safeDi, pid::trueDi, pid::tunerMute, pid::compOn,
                                pid::envOn, pid::eqOn })
            expect(ids.contains(id), juce::String("precondition: a bound toggle for ") + id);

        auto setAll = [&](bool on)
        {
            for (auto* control : toggles) // the EQ head's eqOn among them, which the chain row's EQ key mirrors
                control->getParameter()->setValueNotifyingHost(on ? 1.0f : 0.0f);
        };
        for (const bool on : { false, true, false })
        {
            setAll(on);
            const juce::String state = on ? "on" : "off";
            for (auto* control : toggles)
            {
                auto& key = control->getToggle();
                const auto where = " (" + control->getParameterId() + ", " + state + ")";
                expect(key.getToggleState() == on, "precondition: the toggle follows the parameter" + where);
                expectEquals(key.getButtonText(), juce::String(on ? "On" : "Off"), "the key's text" + where);
                auto* handler = key.getAccessibilityHandler();
                expect(handler != nullptr, "precondition: accessibility" + where);
                if (handler == nullptr)
                    continue;
                expectEquals(handler->getTitle(), control->getParameter()->getName(64), "the screen reader's name" + where);
                expect(handler->getCurrentState().isChecked() == on, "the screen reader's checked state" + where);
                if (auto* value = handler->getValueInterface())
                    expectEquals(value->getCurrentValueAsString(), juce::String(on ? "On" : "Off"),
                                 "the screen reader's value" + where);
            }

            // The chain row's EQ key reads its state too; "IR" and "Mute" are named by their verb (the lamp shows it).
            auto& eqKey = panel.getChainRow().getEqOn();
            expect(eqKey.isOn() == on && eqKey.getToggleState() == on, "precondition: the EQ mirror follows (" + state + ")");
            expectEquals(eqKey.getButtonText(), juce::String(on ? "On" : "Off"), "the chain row's EQ key (" + state + ")");

            // Everything else: no key that is off anywhere in the editor (row, pages, heads, tuner) reads "On".
            if (!on)
            {
                int offKeys = 0;
                visitTree(panel, [&](juce::Component& c)
                          {
                              if (auto* button = dynamic_cast<juce::Button*>(&c); button != nullptr && !button->getToggleState())
                              {
                                  offKeys += button->isToggleable() ? 1 : 0;
                                  expect(!button->getButtonText().trim().equalsIgnoreCase("on"),
                                         "an off key reads \"On\": " + button->getTitle());
                              }
                          });
                expectGreaterThan(offKeys, (int) toggles.size(), "precondition: the walk found the off keys");
            }
        }
    }

    void bindingIncludesHiddenPages()
    {
        beginTest("Every BoundControl in the editor is one the panel reports, once per ID, hidden pages included; the "
                  "tuner's Mute and A4 are bound in the window");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        auto& panel = editor->getMainPanel();
        const auto reported = panel.getControls();
        std::vector<BoundControl*> found;
        visitTree(panel, [&](juce::Component& c)
                  {
                      if (auto* control = dynamic_cast<BoundControl*>(&c))
                          found.push_back(control);
                  });
        expectEquals((int) found.size(), (int) reported.size(), "the panel reports every BoundControl it holds");
        int hidden = 0;
        juce::StringArray ids;
        for (auto* control : found)
        {
            expect(std::find(reported.begin(), reported.end(), control) != reported.end(),
                   control->getParameterId() + " is a BoundControl the panel doesn't report");
            expect(!ids.contains(control->getParameterId()), control->getParameterId() + " is bound twice");
            ids.add(control->getParameterId());
            hidden += control->isShowing() ? 0 : 1;
        }
        expectGreaterThan(hidden, 40, "precondition: most controls sit on hidden pages");
        expectEquals(ids.size(), (int) umbriel::params::registry.size(), "every parameter, Quality included (on Amp + Cab)");
        int inHeader = 0;
        visitTree(editor->getHeader(), [&](juce::Component& c) { inHeader += dynamic_cast<BoundControl*>(&c) != nullptr ? 1 : 0; });
        expectEquals(inHeader, 0, "the header binds nothing: its Full / Lite is a mirror");

        auto& mute = panel.getHero().getTunerMute();
        auto& reference = panel.getHero().getTunerReference();
        expect(mute.isBound() && mute.getParameterId() == pid::tunerMute && mute.isShowing(), "the window binds Tuner Mute");
        expect(reference.isBound() && reference.getParameterId() == pid::tunerReference && reference.isShowing(),
               "the window binds the A4 reference");
        auto* muteParameter = processor.parameters.getParameter(pid::tunerMute);
        mute.getToggle().setToggleState(true, juce::sendNotificationSync);
        expect(muteParameter->getValue() > 0.5f, "the Mute key mutes the tuner");
        mute.getToggle().setToggleState(false, juce::sendNotificationSync);
        reference.getSlider().setValue(432.0, juce::sendNotificationSync);
        expectWithinAbsoluteError(UiModel(processor).getValue(pid::tunerReference), 432.0f, 0.51f, "A4 432 Hz");
    }

    void warningForMissingCapture()
    {
        beginTest("A session's missing capture shows the warning look on the Amp + Cab station");
        juce::MemoryBlock blob;
        expect(stateFixtures.getChildFile("session-schema0.bin").loadFileAsData(blob) && blob.getSize() > 8,
               "precondition: state fixture");
        UmbrielProcessor processor;
        {
            UiModel model(processor);
            MainPanel panel(model);
            expect(!panel.getChainRow().isCaptureWarning(), "no capture: no warning");
            expectEquals(panel.getChainRow().getCaptureName().getText(), juce::String("No capture"));
        }
        processor.setStateInformation(blob.getData(), (int) blob.getSize());
        expect(processor.getSlotReference(Slot::model).status == umbriel::state::SlotStatus::missing,
               "precondition: the fixture's capture is missing");
        UiModel model(processor);
        MainPanel panel(model);
        auto& row = panel.getChainRow();
        expect(row.isCaptureWarning(), "missing: the warning look");
        expect(row.getCaptureName().getText().startsWith("Missing: A2.nam"), "names it: " + row.getCaptureName().getText());
        expect(row.getCaptureName().findColour(juce::Label::textColourId)
                   == umbriel::ui::tokenColour(row, umbriel::ui::Token::warning),
               "in the warning colour");
        expect(row.getTab(Station::ampCab).getTitle().contains("Missing"), "and says so to screen readers");
    }

    // A readout source with the UiModel's two readout accessors, at chosen nonzero values.
    struct FakeReadouts
    {
        float cpu = 0.0f, latency = 0.0f;
        float getCpuLoad() const { return cpu; }
        float getLatencyMs() const { return latency; }
    };

    void footerReadouts()
    {
        beginTest("The footer reads CPU and latency from the readouts, the host rate and the engine rate");
        UmbrielProcessor processor;
        processor.setRateAndBufferSizeDetails(44100.0, 256);
        processor.prepareToPlay(44100.0, 256);
        expect(processor.getLatencySamples() > 0, "precondition: 44.1 kHz reports a latency (the boundary resampler)");
        UiModel model(processor);
        {
            // The real editor's footer shows the real processor's readouts (UiModel over U4's published values): the
            // latency the processor reports to the host, in ms at 44.1 kHz (nonzero: the boundary resampler), and the
            // audio callback's load after it processed (nonzero: a capture plays).
            const double expectedMs = 1000.0 * processor.getLatencySamples() / 44100.0;
            expectWithinAbsoluteError((double) model.getLatencyMs(), expectedMs, 1.0e-3, "precondition: the latency readout");
            expect(processor.loadFile(Slot::model, juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam")).isEmpty(),
                   "precondition: a capture loads");
            juce::AudioBuffer<float> buffer(2, 256);
            juce::MidiBuffer midi;
            for (int k = 0; k < 200; ++k)
            {
                for (int i = 0; i < 256; ++i)
                    buffer.setSample(0, i, 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * (k * 256 + i) / 44100.0));
                buffer.clear(1, 0, 256);
                processor.processBlock(buffer, midi);
            }
            const float load = model.getCpuLoad();
            expect(umbriel::ui::Footer::formatCpu(load) != umbriel::ui::Footer::formatCpu(0.0f),
                   "precondition: a measurable CPU load (" + juce::String(load, 4) + ")");
            WindowedEditor host(processor);
            expect(host.editor != nullptr, "precondition: the editor opens");
            if (host.editor != nullptr)
            {
                host.editor->refreshNow();
                const auto text = host.editor->getMainPanel().getFooter().getText();
                logMessage("  editor footer: " + text);
                expect(text.contains(umbriel::ui::Footer::formatLatency((float) expectedMs)),
                       "the editor's footer shows the reported latency (" + juce::String(expectedMs, 2) + " ms): " + text);
                expect(!text.contains(umbriel::ui::Footer::formatLatency(0.0f)), "not a zero latency: " + text);
                expect(text.contains(umbriel::ui::Footer::formatCpu(model.getCpuLoad())), "the CPU readout: " + text);
                expect(!text.contains(umbriel::ui::Footer::formatCpu(0.0f)), "not a zero CPU load: " + text);
                expect(text.contains("44.1 kHz") && text.contains("256"), "rate and block: " + text);
                expect(text.contains("Engine 48 kHz"), "the engine rate");
            }
        }

        // The same reading path (readoutsOf + refresh) over a source with nonzero values: a footer that ignores its
        // source, or a readoutsOf that doesn't call it, fails here.
        FakeReadouts source { 0.375f, 2.7f };
        umbriel::ui::Footer fake(model, umbriel::ui::Footer::readoutsOf(source));
        logMessage("  footer: " + fake.getText());
        expect(fake.getText().contains("CPU 37.5 %"), "a CPU readout of 0.375 reads 37.5 %: " + fake.getText());
        expect(fake.getText().contains("Latency 2.7 ms"), "a latency readout of 2.7 ms: " + fake.getText());
        source.cpu = 0.5f;
        source.latency = 11.6f;
        fake.refresh();
        expect(fake.getText().contains("CPU 50.0 %") && fake.getText().contains("Latency 11.6 ms"),
               "refresh() follows the readouts: " + fake.getText());
        processor.releaseResources();
    }

    // F3: the page area is N3's page well (N3-final: x 16..1424, y 478..868 of the 1440 x 900 editor), the size every
    // page is laid out for, and nothing on any page (MORE open or closed) reaches outside it.
    void pageWellFits()
    {
        beginTest("The page area is N3's 1408 x 390 well at (16, 478); every page's contents fit inside it, MORE open or "
                  "closed");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        editor->setSizeConstrained(UmbrielEditor::baseWidth, UmbrielEditor::baseHeight);
        expectEquals(editor->getWidth(), 1440, "precondition: the base size");
        auto& pages = editor->getMainPanel().getPageHost();
        const auto well = editor->getLocalArea(&pages, pages.getLocalBounds());
        expect(well == juce::Rectangle<int>(16, 478, 1408, 390), "the page well: " + well.toString());
        expectEquals(pages.getWidth(), (int) umbriel::ui::StationPage::baseWidth, "the pages' layout width");
        expectEquals(pages.getHeight(), (int) umbriel::ui::StationPage::baseHeight, "the pages' layout height");

        int checked = 0;
        for (auto station : umbriel::ui::allStations)
        {
            editor->getMainPanel().selectStation(station);
            auto* page = dynamic_cast<umbriel::ui::StationPage*>(&pages.getVisiblePage());
            if (page == nullptr)
                return expect(false, "precondition: a station page");
            expect(page->getBounds() == pages.getLocalBounds(), "the page fills the well");
            for (const bool more : { false, true })
            {
                if (more && page->getMoreButton() == nullptr)
                    continue;
                page->setMoreOpen(more);
                const auto where = " (" + umbriel::ui::stationName(station) + (more ? ", MORE open)" : ")");
                visitTree(*page, [&](juce::Component& c)
                          {
                              if (&c == page || c.getBounds().isEmpty())
                                  return;
                              for (auto* p = &c; p != page; p = p->getParentComponent())
                                  if (!p->isVisible())
                                      return;
                              const auto area = page->getLocalArea(&c, c.getLocalBounds());
                              expect(page->getLocalBounds().contains(area),
                                     c.getTitle() + " " + area.toString() + " is outside the page" + where);
                              ++checked;
                          });
            }
            page->setMoreOpen(false);
        }
        expectGreaterThan(checked, 200, "precondition: the pages' components were checked");
        editor->getMainPanel().selectStation(Station::input);
    }

    // The selected station's tab and its page are one painted shape (the panel draws it; the row and the page host draw
    // nothing of their own there). The tab has to stay within the page's sides, hold its station's controls (a chip's
    // tab is its whole tray, under the groove), reach down to the page, and no line may cross where they join.
    void tabJoinsPage()
    {
        beginTest("The selected station's tab stays within the page's sides and around its station's controls, a chip's tab "
                  "is its tray, and the tab runs into the page with no line across the join");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        editor->setSizeConstrained(UmbrielEditor::baseWidth, UmbrielEditor::baseHeight);
        expectEquals(editor->getWidth(), 1440, "precondition: the base size");
        auto& panel = editor->getMainPanel();
        auto& row = panel.getChainRow();
        auto& pages = panel.getPageHost();
        const auto well = panel.getLocalArea(&pages, pages.getLocalBounds());
        const auto ground = umbriel::ui::tokenColour(panel, umbriel::ui::Token::surfaceRaised);
        const auto near = [](juce::Colour a, juce::Colour b)
        {
            return std::abs(a.getRed() - b.getRed()) <= 4 && std::abs(a.getGreen() - b.getGreen()) <= 4
                   && std::abs(a.getBlue() - b.getBlue()) <= 4;
        };
        expect(row.getTabBounds(Station::comp) == row.getTabBounds(Station::envFilter), "the Pre tray's chips share its tab");
        expect(row.getTabBounds(Station::translate) != row.getTabBounds(Station::comp), "the Post tray has its own");

        for (auto station : umbriel::ui::allStations)
        {
            panel.selectStation(station);
            const auto name = umbriel::ui::stationName(station);
            const auto tabInRow = row.getTabBounds(station);
            const auto tab = panel.getLocalArea(&row, tabInRow);
            expect(tab.getX() >= well.getX() && tab.getRight() <= well.getRight(),
                   name + ": the tab is within the page's sides: " + tab.toString());
            expect(tab.getBottom() == row.getBottom() && well.getY() - tab.getBottom() <= 4, name + ": the tab reaches the page");

            // Its station's controls are inside it (a chip sits on its tray tab's top edge).
            auto& view = row.getStationView(station);
            const bool chip = row.getTab(station).isChip();
            int inside = 0;
            for (auto* child : view.getChildren())
            {
                if (!child->isVisible() || child->getBounds().isEmpty())
                    continue;
                const auto area = row.getLocalArea(child, child->getLocalBounds());
                expect(area.getX() >= tabInRow.getX() + 2 && area.getRight() <= tabInRow.getRight() - 2,
                       name + ": " + child->getTitle() + " " + area.toString() + " is outside the tab " + tabInRow.toString());
                if (!chip)
                    expect(area.getY() >= tabInRow.getY(), name + ": " + child->getTitle() + " is above the tab");
                ++inside;
            }
            expectGreaterThan(inside, 0, name + ": precondition: the station has controls");
            if (chip)
                expect(row.getTab(station).getBoundsInParent().getBottom() + view.getY() >= tabInRow.getY(),
                       name + ": the chip touches its tray's tab");

            // Painted: straight down from inside the tab's foot into the page it is one ground, with no line across;
            // away from the tab the page keeps its top edge.
            const auto shot = panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.0f);
            const int x = tab.getX() + 5;
            int crossings = 0;
            for (int y = tab.getBottom() - 6; y <= well.getY() + 6; ++y)
                if (!near(shot.getPixelAt(x, y), ground))
                    ++crossings;
            expectEquals(crossings, 0, name + ": the tab runs into the page with no line across the join");
            const int away = tab.getCentreX() < well.getCentreX() ? well.getRight() - 40 : well.getX() + 40;
            bool edge = false;
            for (int y = well.getY() - 1; y <= well.getY() + 1; ++y)
                edge = edge || !near(shot.getPixelAt(away, y), ground);
            expect(edge, name + ": away from the tab the page has its top edge");
            expect(near(shot.getPixelAt(away, well.getY() + 4), ground), name + ": precondition: the page's ground");
        }
        panel.selectStation(Station::input);
    }

    // The Amp + Cab lanes are a picture of what plays (engine::ModeMix): they have to follow the mode, the bypasses and
    // whether a capture plays at all, and the capture line has to read as a player's words, not NAM's class names.
    void lanesFollowWhatPlays()
    {
        beginTest("The Amp + Cab lanes follow what plays: the DI with no capture, both bands in Split and Blend, the amp "
                  "alone in Amp, the DI in DI mode and under Safe DI or True DI; the capture line reads plainly");
        using Lanes = umbriel::ui::ChainRow::LaneState;
        UmbrielProcessor processor;
        processor.prepareToPlay(48000.0, 128);
        UiModel model(processor);
        MainPanel panel(model);
        auto& row = panel.getChainRow();
        const auto set = [&](const char* id, float physical)
        {
            auto* parameter = processor.parameters.getParameter(id);
            parameter->setValueNotifyingHost(parameter->convertTo0to1(physical));
            row.refresh(true);
        };
        const auto dimmed = [](juce::Component& c) { return c.getAlpha() < 0.9f; };

        row.refresh(true);
        expect(row.getLaneState() == Lanes::di, "no capture: the DI plays, whatever the mode");
        expectEquals(row.getCleanCaption().getText(), juce::String("DI"));
        expect(dimmed(row.getDrive()) && dimmed(row.getAmpLevel()) && dimmed(row.getLowGlue()) && dimmed(row.getCleanLevel()),
               "no capture: every lane knob is dimmed");
        set(pid::mode, (float) pid::modeSplit);
        expect(row.getLaneState() == Lanes::di, "no capture, Split mode: still the DI");

        expect(processor.loadFile(Slot::model, juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam")).isEmpty(),
               "precondition: the A2 example capture loads");
        set(pid::mode, (float) pid::modeSplit);
        expect(row.getLaneState() == Lanes::bands, "a capture in Split: both bands");
        expectEquals(row.getCleanCaption().getText(), juce::String("CLEAN BAND"));
        expect(!dimmed(row.getDrive()) && !dimmed(row.getAmpLevel()) && !dimmed(row.getLowGlue()) && !dimmed(row.getCleanLevel()),
               "Split: no lane knob is dimmed");
        expectEquals(row.getCaptureState().getText(), juce::String::fromUTF8("A2 \xc2\xb7 48 kHz"), "the capture line");
        const auto detail = model.getSlotInfo(UiModel::Slot::model).detail;
        expect(detail.startsWith(row.getCaptureState().getText()) && detail.contains("Full/Lite") && detail.contains("loudness")
                   && !detail.contains("Slimmable") && !detail.contains("|"),
               "the card's line carries the rest in plain words: " + detail);

        set(pid::mode, (float) pid::modeBlend);
        expect(row.getLaneState() == Lanes::bands, "Blend: both bands");
        set(pid::mode, (float) pid::modeAmp);
        expect(row.getLaneState() == Lanes::ampOnly, "Amp: the amp alone");
        expect(!dimmed(row.getDrive()) && !dimmed(row.getAmpLevel()) && dimmed(row.getLowGlue()) && dimmed(row.getCleanLevel())
                   && dimmed(row.getCleanCaption()),
               "Amp: the clean lane is dimmed, the amp lane isn't");
        set(pid::mode, (float) pid::modeDi);
        expect(row.getLaneState() == Lanes::di, "DI mode: the DI");
        expect(dimmed(row.getDrive()) && dimmed(row.getLowGlue()) && !dimmed(row.getCleanCaption()), "DI: both lanes' knobs are dimmed");
        expectEquals(row.getCleanCaption().getText(), juce::String("DI"));

        set(pid::mode, (float) pid::modeSplit);
        for (const char* bypass : { pid::safeDi, pid::trueDi })
        {
            expect(row.getLaneState() == Lanes::bands, "precondition: back to both bands");
            set(bypass, 1.0f);
            expect(row.getLaneState() == Lanes::di, juce::String(bypass) + " on: the DI");
            set(bypass, 0.0f);
        }
        expect(row.getLaneState() == Lanes::bands, "the bypasses off: both bands again");
        processor.releaseResources();
    }

    void tunerNoteFits()
    {
        beginTest("The tuner's big note fits every note name (sharps too), its octave follows the note, and the cents with "
                  "their unit fit after it");
        UmbrielProcessor processor;
        UiModel model(processor);
        MainPanel panel(model);
        panel.setBounds(0, 0, MainPanel::preferredWidth, MainPanel::preferredHeight);
        auto& hero = panel.getHero();
        expect(hero.getWidth() > 0, "precondition: the window is laid out");
        const juce::Font noteFont { juce::FontOptions { umbriel::ui::HeroDisplay::tunerNoteHeight } };
        const juce::Font centsFont { juce::FontOptions { umbriel::ui::HeroDisplay::tunerCentsHeight } };
        const juce::Font unitFont { juce::FontOptions { umbriel::ui::HeroDisplay::tunerCentsUnitHeight } };
        const float centsWidth = juce::GlyphArrangement::getStringWidth(centsFont, "-50") + (float) umbriel::ui::HeroDisplay::tunerCentsUnitGap
                                 + juce::GlyphArrangement::getStringWidth(unitFont, umbriel::ui::HeroDisplay::tunerCentsUnit);
        int sharps = 0;
        for (int semitone = 0; semitone < 12; ++semitone)
        {
            umbriel::analysis::TunerReading reading;
            reading.hz = 440.0 * std::pow(2.0, (semitone - 9) / 12.0) / 8.0; // C1 .. B1
            umbriel::analysis::Tuner::describeNote(reading, 440.0);
            const juce::String name(reading.noteName);
            sharps += name.containsChar('#') ? 1 : 0;
            const auto layout = hero.getTunerNoteLayout(name);
            const float width = juce::GlyphArrangement::getStringWidth(noteFont, name);
            expect((float) layout.note.getWidth() >= width, name + ": the note box (" + juce::String(layout.note.getWidth())
                                                                + " px) holds the note (" + juce::String(width, 1) + " px)");
            expect((float) layout.octave.getX() >= (float) layout.note.getX() + width, name + ": the octave follows the note");
            expect(layout.octave.getWidth() >= 10 && layout.octave.getRight() <= hero.getTunerMute().getX(),
                   name + ": the octave has room before the Mute key");
            expect((float) layout.rest.getWidth() >= centsWidth,
                   name + ": the cents and their unit (" + juce::String(centsWidth, 1) + " px) fit after it");
        }
        expectEquals(sharps, 5, "precondition: the tuner names five sharps");
    }

    void timersStopWhenHidden()
    {
        beginTest("Nothing on the chain row or the pages runs a timer while hidden; the editor's tick stops when hidden");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr && editor->getPeer() != nullptr, "precondition: the editor is in a window");
        if (editor == nullptr)
            return;
        auto& panel = editor->getMainPanel();
        // Sees components that are publicly a juce::Timer (a private Timer base is invisible to dynamic_cast), and the
        // station pages' own UI timers (StationPage's private Timer, through isTicking()).
        const auto runningTimers = [](juce::Component& root, bool onlyHidden)
        {
            int n = 0;
            visitTree(root, [&](juce::Component& c)
                      {
                          const bool hiddenOk = !onlyHidden || !c.isShowing();
                          if (auto* timer = dynamic_cast<juce::Timer*>(&c); timer != nullptr && timer->isTimerRunning() && hiddenOk)
                              ++n;
                          if (auto* page = dynamic_cast<umbriel::ui::StationPage*>(&c); page != nullptr && page->isTicking() && hiddenOk)
                              ++n;
                      });
            return n;
        };
        for (auto s : umbriel::ui::allStations)
        {
            panel.selectStation(s);
            editor->refreshNow();
            expectEquals(runningTimers(panel.getPageHost(), true), 0,
                         umbriel::ui::stationName(s) + " shown: no hidden page runs a timer");
            auto* shown = dynamic_cast<umbriel::ui::StationPage*>(&panel.getPageHost().getPage(s));
            expect(shown != nullptr && shown->isTicking(), umbriel::ui::stationName(s) + ": precondition: the shown page ticks");
        }
        expect(editor->isRefreshTimerRunning(), "precondition: the editor ticks while shown");
        editor->setVisible(false);
        expect(!editor->isRefreshTimerRunning(), "hidden: the editor's tick stops (the row and pages refresh from it)");
        expectEquals(runningTimers(panel.getChainRow(), false) + runningTimers(panel.getPageHost(), false), 0,
                     "hidden: no row or page timer runs");
        editor->setVisible(true);
        expect(editor->isRefreshTimerRunning(), "shown again: it ticks");
    }

    // Not a check: with UMBRIEL_WRITE_EDITOR_SHOTS=<dir> set, renders the real editor at 100 % (1440 x 900, an A2
    // capture at 48 kHz) while a bass-like riff (BassRiff) plays through the real processor, so the sonar, tuner,
    // meters and history graphs show a signal. There is no message loop here, so the test drives what the timers would:
    // the processor's tuner analysis, the editor's tick, the shown page's tick and the sonar's frames, about 30 times a
    // second of audio. Comp, the Env filter, EQ and Translate are switched on so their pages have something to draw.
    // Writes, in <dir>:
    //   editor-<station>.png   the whole editor (dark) with each station's page selected, for looking at the layout;
    //   editor.png             the whole editor on the Amp + Cab page; editor-light.png the same in the light theme;
    //   page-<station>.png     each page alone; header.png, window.png, chain-row.png those parts alone.
    // docs/images/ holds the user guide's copies (docs/images/README.md says how to refresh them).
    void writeEditorShots()
    {
        const auto dir = juce::SystemStats::getEnvironmentVariable("UMBRIEL_WRITE_EDITOR_SHOTS", {});
        if (dir.isEmpty())
            return;
        beginTest("Editor shots (UMBRIEL_WRITE_EDITOR_SHOTS)");
        const juce::File out(dir);
        expect(out.createDirectory().wasOk(), "the shots directory: " + dir);
        constexpr int blockSize = 128, samplesPerTick = 1600; // 30 UI ticks a second at 48 kHz
        UmbrielProcessor processor;
        processor.setRateAndBufferSizeDetails(BassRiff::sampleRate, blockSize);
        processor.prepareToPlay(BassRiff::sampleRate, blockSize);
        expect(processor.loadFile(Slot::model, juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam")).isEmpty(),
               "precondition: a capture loads");
        const auto set = [this, &processor](const char* id, float physical)
        {
            auto* p = processor.parameters.getParameter(id);
            expect(p != nullptr, juce::String("precondition: the parameter ") + id);
            if (p != nullptr)
                p->setValueNotifyingHost(p->convertTo0to1(physical));
        };
        set(pid::compOn, 1.0f);
        set(pid::compAmount, 6.0f);
        set(pid::envOn, 1.0f);
        set(pid::eqOn, 1.0f);
        set(pid::eqBass, 3.0f);
        set(pid::eqLowMid, -2.5f);
        set(pid::eqHighMid, 2.0f);
        set(pid::translateAmount, 30.0f);
        processor.updateAutoAlign(true);
        processor.waitForAutoAlign(60000);
        processor.updateLevelLock(true);
        processor.waitForLevelLock();
        processor.syncAlignSeeds();

        UmbrielEditor::forgetInstanceSizesForTesting();
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr && editor->getWidth() == 1440 && editor->getHeight() == 900,
               "precondition: the editor at 100 %");
        if (editor == nullptr)
            return;
        editor->setThemeVariant(umbriel::ui::ThemeVariant::dark);
        auto& panel = editor->getMainPanel();

        BassRiff riff;
        const int channels = juce::jmax(1, processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels());
        juce::AudioBuffer<float> buffer(channels, blockSize);
        juce::MidiBuffer midi;
        double nowMs = 0.0;
        int sinceTick = 0;
        const auto play = [&](int samples)
        {
            auto* page = dynamic_cast<umbriel::ui::StationPage*>(&panel.getPageHost().getVisiblePage());
            auto* eqPage = dynamic_cast<umbriel::ui::EqPage*>(page); // its spectrum runs on its own frame timer
            for (int done = 0; done < samples; done += blockSize)
            {
                buffer.clear();
                riff.fill(buffer.getWritePointer(0), blockSize);
                for (int ch = 1; ch < processor.getTotalNumInputChannels(); ++ch)
                    buffer.copyFrom(ch, 0, buffer, 0, 0, blockSize);
                processor.processBlock(buffer, midi);
                if ((sinceTick += blockSize) < samplesPerTick)
                    continue;
                sinceTick -= samplesPerTick;
                processor.analyseTuner();
                editor->refreshNow();
                if (page != nullptr)
                    page->tick();
                nowMs += 34.0; // just over the sonar's 30 fps frame interval: every tick draws a row
                panel.getHero().getSonar().advance(nowMs);
                if (eqPage != nullptr)
                    eqPage->getCurve().advanceSpectrum(nowMs);
            }
        };
        const auto write = [&](juce::Component& part, const juce::String& fileName)
        {
            const auto area = editor->getLocalArea(&part, part.getLocalBounds());
            const auto image = editor->createComponentSnapshot(area, true, 1.0f);
            const auto file = out.getChildFile(fileName);
            file.deleteFile();
            juce::FileOutputStream stream(file);
            juce::PNGImageFormat png;
            expect(stream.openedOk() && png.writeImageToStream(image, stream), "wrote " + file.getFullPathName());
            logMessage("  " + file.getFullPathName());
        };

        play(2 * BassRiff::loopSamples); // fills the sonar's history
        for (auto s : umbriel::ui::allStations)
        {
            panel.selectStation(s);
            play(BassRiff::loopSamples);
            auto name = umbriel::ui::stationName(s).toLowerCase().removeCharacters(" +").replaceCharacter(' ', '-');
            write(*editor, "editor-" + name + ".png");
            write(panel.getPageHost(), "page-" + name + ".png");
            if (s == Station::ampCab)
            {
                write(*editor, "editor.png");
                write(editor->getHeader(), "header.png");
                write(panel.getHero(), "window.png");
                write(panel.getChainRow(), "chain-row.png");
            }
        }
        panel.selectStation(Station::ampCab);
        // The chain row with the amp alone and with the DI playing (layout checks: the idle lane and its knobs dim).
        for (const auto& [mode, name] : { std::pair { pid::modeAmp, "amp" }, std::pair { pid::modeDi, "di" } })
        {
            set(pid::mode, (float) mode);
            play(BassRiff::loopSamples / 3);
            write(panel.getChainRow(), juce::String("chain-row-mode-") + name + ".png");
        }
        set(pid::mode, (float) pid::modeSplit);
        editor->setThemeVariant(umbriel::ui::ThemeVariant::light);
        play(BassRiff::loopSamples);
        write(*editor, "editor-light.png");
        processor.releaseResources();
    }
};

static ChainRowTests chainRowTests;
} // namespace
