// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Editor accessibility (N20) on the real processor and editor, in a desktop window (JUCE creates accessibility
// handlers only for components in a window): every interactive element has an accessible name, every value control
// speaks its value (in its unit), Tab visits every control in signal order, the keyboard operates knobs, toggles and
// choices as one host gesture each, and focus draws the theme's focus ring (through the LookAndFeel's focus seam, since a
// headless machine may never focus a window).

#include <algorithm>
#include <typeinfo>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/UiSettings.h"
#include "ui/pages/Pages.h"

namespace
{
using umbriel::ui::BoundControl;

struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-a11y-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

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

bool isInteractive(juce::AccessibilityRole role)
{
    using R = juce::AccessibilityRole;
    return role == R::button || role == R::toggleButton || role == R::radioButton || role == R::comboBox
        || role == R::slider || role == R::editableText;
}

void collectBoundControls(juce::Component& root, std::vector<BoundControl*>& out)
{
    for (auto* child : root.getChildren())
    {
        if (auto* control = dynamic_cast<BoundControl*>(child))
            out.push_back(control);
        collectBoundControls(*child, out);
    }
}

// Counts the pixels within a small tolerance of `colour`.
int countPixels(const juce::Image& image, juce::Colour colour)
{
    int n = 0;
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
        {
            const auto p = image.getPixelAt(x, y);
            if (std::abs(p.getRed() - colour.getRed()) < 12 && std::abs(p.getGreen() - colour.getGreen()) < 12
                && std::abs(p.getBlue() - colour.getBlue()) < 12 && p.getAlpha() > 200)
                ++n;
        }
    return n;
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

class AccessibilityTests : public juce::UnitTest
{
public:
    AccessibilityTests() : juce::UnitTest("Editor accessibility", "Accessibility") {}

    void runTest() override
    {
        ScratchDir settingsDir;
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting(settingsDir.dir);
        namesAndValues();
        focusOrder();
        keyboardOperation();
        focusRing();
        umbriel::ui::UiSettings::setDefaultDirectoryForTesting({});
    }

private:
    // Checks every visible interactive element under `root`; returns how many were checked.
    int checkTree(juce::Component& root, const juce::String& where)
    {
        int checked = 0;
        std::function<void(juce::Component&)> visit = [&](juce::Component& c)
        {
            if (!c.isVisible())
                return;
            if (auto* handler = c.getAccessibilityHandler(); handler != nullptr && !handler->isIgnored()
                                                             && isInteractive(handler->getRole()))
            {
                ++checked;
                const auto title = handler->getTitle().trim();
                expect(title.isNotEmpty(), where + ": an unnamed " + juce::String(typeid(c).name()) + " at "
                                               + root.getLocalArea(&c, c.getLocalBounds()).toString());
                if (c.isEnabled() && handler->getValueInterface() != nullptr
                    && (handler->getRole() == juce::AccessibilityRole::slider
                        || handler->getRole() == juce::AccessibilityRole::comboBox))
                    expect(handler->getValueInterface()->getCurrentValueAsString().trim().isNotEmpty(),
                           where + ": " + title + " has no accessible value");
            }
            for (auto* child : c.getChildren())
                visit(*child);
        };
        visit(root);
        return checked;
    }

    // Each control speaks for its parameter: the focus target carries the full name and a description, and a knob's
    // value carries its unit.
    int checkBoundControls(juce::Component& root, const juce::String& where)
    {
        std::vector<BoundControl*> controls;
        collectBoundControls(root, controls);
        int checked = 0;
        for (auto* control : controls)
        {
            // N3: a choice a page shows as keys keeps its bound control hidden; the keys speak for it (each named
            // "<parameter>: <item>", the selected one checked).
            if (auto* keys = dynamic_cast<umbriel::ui::ChoiceKeys*>(control->getParentComponent());
                keys != nullptr && !control->isVisible())
            {
                if (!keys->isShowing()) // on a hidden page (the editor is in a window, so isShowing() means shown)
                    continue;
                ++checked;
                const auto id = control->getParameterId();
                const int selected = control->isBound()
                                         ? juce::roundToInt(control->getParameter()->convertFrom0to1(control->getParameter()->getValue()))
                                         : -1;
                expectGreaterThan(keys->getNumKeys(), 1, where + ": " + id + " has keys");
                for (int k = 0; k < keys->getNumKeys(); ++k)
                {
                    auto* handler = keys->getKey(k).getAccessibilityHandler();
                    expect(handler != nullptr, where + ": " + id + " key " + juce::String(k) + " has no accessibility handler");
                    if (handler == nullptr)
                        continue;
                    if (control->isBound())
                        expect(handler->getTitle().startsWith(control->getParameter()->getName(64)),
                               where + ": " + id + " key named for its parameter: " + handler->getTitle());
                    expect(handler->getCurrentState().isChecked() == (k == selected),
                           where + ": " + id + " key " + juce::String(k) + ": only the selected item is checked");
                }
                continue;
            }
            if (!control->isVisible() || !control->getParentComponent()->isVisible())
                continue;
            ++checked;
            const auto id = control->getParameterId();
            auto& target = control->getFocusTarget();
            auto* handler = target.getAccessibilityHandler();
            expect(handler != nullptr, where + ": " + id + " has no accessibility handler");
            if (handler == nullptr)
                continue;
            const auto expectedName = control->isBound() ? control->getParameter()->getName(64) : control->getTitle();
            expect(expectedName.isNotEmpty(), where + ": " + id + " precondition: a name");
            expectEquals(handler->getTitle(), expectedName, where + ": " + id + " accessible name");
            expect(handler->getDescription().isNotEmpty(), where + ": " + id + " has no accessible description");
            if (!control->isBound())
                continue;
            auto* value = handler->getValueInterface();
            if (control->getShape() == BoundControl::Shape::toggle)
            {
                const bool on = control->getParameter()->getValue() > 0.5f;
                expect((handler->getCurrentState().isChecked()) == on, where + ": " + id + " toggle state");
                continue;
            }
            expect(value != nullptr, where + ": " + id + " has no accessible value");
            if (value == nullptr)
                continue;
            const auto text = value->getCurrentValueAsString();
            expect(text.trim().isNotEmpty(), where + ": " + id + " has an empty accessible value");
            if (const auto unit = control->getParameter()->getLabel(); unit.isNotEmpty())
                expect(text.contains(unit), where + ": " + id + " value \"" + text + "\" lacks its unit " + unit);
        }
        return checked;
    }

    void namesAndValues()
    {
        beginTest("Every control has an accessible name, and every value control speaks its value in its unit");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr && editor->getPeer() != nullptr, "precondition: the editor is in a window");
        if (editor == nullptr)
            return;
        expect(editor->getMainPanel().getAccessibilityHandler() != nullptr, "precondition: accessibility handlers exist");

        auto& panel = editor->getMainPanel();
        // N3: each station's page in turn (they replaced the drawers); the window's tuner controls show on every one,
        // so they count once per page.
        int interactive = 0, bound = 0;
        for (auto station : umbriel::ui::allStations)
        {
            panel.selectStation(station);
            editor->refreshNow();
            interactive += checkTree(*editor, umbriel::ui::stationName(station) + " page");
            bound += checkBoundControls(*editor, umbriel::ui::stationName(station) + " page");
            // And with its MORE fold open (the folded controls replace the graph).
            if (auto* page = dynamic_cast<umbriel::ui::StationPage*>(&panel.getPageHost().getPage(station));
                page != nullptr && page->getMoreButton() != nullptr)
            {
                page->setMoreOpen(true);
                const auto where = umbriel::ui::stationName(station) + " page, MORE open";
                auto* first = page->findControl(page->getMoreIds()[0]);
                auto* fold = first != nullptr ? first->getParentComponent() : nullptr;
                expect(fold != nullptr && fold->isShowing(), where + ": precondition: the fold shows");
                if (fold != nullptr)
                {
                    interactive += checkTree(*fold, where);
                    bound += checkBoundControls(*fold, where); // the folded controls only (the rest counted above)
                }
                page->setMoreOpen(false);
            }
        }
        editor->setDevPanelShown(true);
        interactive += checkTree(*editor, "Dev panel");
        bound += checkBoundControls(*editor, "Dev panel");
        editor->setDevPanelShown(false);

        expectGreaterThan(interactive, 60, "precondition: the walk found the controls");
        expectGreaterOrEqual(bound, 2 * (int) umbriel::params::registry.size(),
                             "precondition: every registry parameter was checked on both panels");
    }

    void focusOrder()
    {
        beginTest("Tab visits every control, in signal order: header, window, the chain row's stations, the open page");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        auto& panel = editor->getMainPanel();

        // N3: the module grid and its drawers became the chain row and one page per station.
        const auto checkOrder = [&](const juce::String& where, umbriel::ui::Station open)
        {
            juce::KeyboardFocusTraverser traverser;
            const auto order = traverser.getAllComponents(editor);
            expect(!order.empty(), where + ": precondition: focusable components");
            if (order.empty())
                return;

            // Following Tab from the first component reaches the same components in the same order.
            std::vector<juce::Component*> tabbed { order.front() };
            for (auto* c = order.front(); (c = traverser.getNextComponent(c)) != nullptr && tabbed.size() < 1000;)
                tabbed.push_back(c);
            expect(tabbed == order, where + ": Tab follows the traversal order");

            const auto indexOf = [&order](juce::Component* c)
            {
                const auto it = std::find(order.begin(), order.end(), c);
                return it == order.end() ? -1 : (int) (it - order.begin());
            };
            const int settings = indexOf(&editor->getHeader().getSettingsButton());
            expect(settings >= 0, where + ": Settings is reachable");

            // The window's tuner controls, then the stations in signal order, then the open page's controls (in the
            // page's own order); a hidden page's controls can't be reached.
            auto& tunerMute = panel.getHero().getTunerMute().getFocusTarget();
            int previous = indexOf(&tunerMute);
            expect(previous > settings, where + ": the window's Tuner Mute comes after the header");
            for (auto station : umbriel::ui::allStations)
            {
                const int index = indexOf(&panel.getChainRow().getTab(station));
                expect(index > previous, where + ": " + umbriel::ui::stationName(station) + " is out of signal order");
                previous = juce::jmax(previous, index);
            }
            int checked = 0, previousOnPage = previous;
            for (auto* control : panel.getControls())
            {
                if (!control->isEnabled() || panel.getHero().isParentOf(control))
                    continue;
                const int index = indexOf(&control->getFocusTarget());
                if (!panel.getPageHost().getPage(open).isParentOf(control))
                {
                    expect(index < 0, where + ": " + control->getParameterId() + " (a hidden page) can be reached");
                    continue;
                }
                if (!control->isShowing())
                {
                    // Hidden on the open page: folded under MORE (checked with MORE open below), or a choice the page
                    // shows as keys, whose keys are reached instead, after the row.
                    expect(index < 0, where + ": " + control->getParameterId() + " is hidden but can be reached");
                    if (auto* keys = dynamic_cast<umbriel::ui::ChoiceKeys*>(control->getParentComponent()); keys != nullptr && keys->isShowing())
                        for (int k = 0; k < keys->getNumKeys(); ++k, ++checked)
                            expect(indexOf(&keys->getKey(k)) > previous,
                                   where + ": " + control->getParameterId() + " key " + juce::String(k) + " can't be reached after the row");
                    continue;
                }
                expect(index >= 0, where + ": " + control->getParameterId() + " can't be reached with Tab");
                if (index < 0)
                    continue;
                ++checked;
                expect(index > previousOnPage, where + ": " + control->getParameterId() + " is out of order on its page");
                previousOnPage = index;
            }
            expectGreaterThan(checked, open == umbriel::ui::Station::input ? 1 : 2, where + ": precondition: controls were checked");

            // MORE open: every folded control is reached after the row.
            if (auto* page = dynamic_cast<umbriel::ui::StationPage*>(&panel.getPageHost().getPage(open));
                page != nullptr && page->getMoreButton() != nullptr)
            {
                page->setMoreOpen(true);
                const auto withMore = traverser.getAllComponents(editor);
                const auto at = [&withMore](juce::Component* c)
                {
                    const auto it = std::find(withMore.begin(), withMore.end(), c);
                    return it == withMore.end() ? -1 : (int) (it - withMore.begin());
                };
                const int rowEnd = at(&panel.getChainRow().getTab(umbriel::ui::Station::output));
                int folded = 0;
                for (const auto& id : page->getMoreIds())
                    if (auto* control = page->findControl(id); control != nullptr && control->isEnabled())
                    {
                        ++folded;
                        expect(at(&control->getFocusTarget()) > rowEnd,
                               where + ", MORE open: " + id + " can't be reached after the row");
                    }
                expectGreaterThan(folded, 0, where + ": precondition: MORE controls were checked");
                page->setMoreOpen(false);
            }
        };

        for (auto station : umbriel::ui::allStations)
        {
            panel.selectStation(station);
            checkOrder(umbriel::ui::stationName(station) + " page", station);
        }
    }

    void keyboardOperation()
    {
        namespace pid = umbriel::params;
        beginTest("The keyboard operates knobs, toggles and choices, one host gesture per key");
        UmbrielProcessor processor;
        GestureCounter gestures;
        processor.addListener(&gestures);
        {
            umbriel::ui::UiModel model(processor);
            umbriel::ui::MainPanel panel(model);

            auto* amount = panel.findControl(pid::compAmount);
            expect(amount != nullptr && amount->getShape() == BoundControl::Shape::knob, "precondition: a knob");
            if (amount != nullptr)
            {
                auto* parameter = amount->getParameter();
                auto& knob = amount->getSlider();
                const float start = parameter->getValue();
                expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::upKey)), "Up is handled");
                expectWithinAbsoluteError(parameter->getValue() - start, 0.01f, 0.006f, "Up moves about 1 %");
                expectEquals(gestures.begins, 1, "one gesture begins");
                expectEquals(gestures.ends, 1, "and ends");
                expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::pageDownKey)));
                expect(parameter->getValue() < start - 0.05f, "Page Down moves about 10 %");
                expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::endKey)));
                expectWithinAbsoluteError(parameter->getValue(), 1.0f, 1.0e-4f, "End: maximum");
                expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::homeKey)));
                expectWithinAbsoluteError(parameter->getValue(), 0.0f, 1.0e-4f, "Home: minimum");
                expect(knob.keyPressed(juce::KeyPress(juce::KeyPress::downKey)), "Down at the minimum is handled");
                expectWithinAbsoluteError(parameter->getValue(), 0.0f, 1.0e-4f, "and stays at the minimum");
                expect(!knob.keyPressed(juce::KeyPress('x')), "other keys pass through");
                expect(knob.getWantsKeyboardFocus(), "knobs take keyboard focus");
            }

            auto* compOn = panel.findControl(pid::compOn);
            expect(compOn != nullptr && compOn->getShape() == BoundControl::Shape::toggle, "precondition: a toggle");
            if (compOn != nullptr)
            {
                auto* parameter = compOn->getParameter();
                const bool before = parameter->getValue() > 0.5f;
                expect(static_cast<juce::Component&>(compOn->getToggle()).keyPressed(juce::KeyPress(juce::KeyPress::spaceKey)), "Space is handled");
                expect((parameter->getValue() > 0.5f) != before, "Space flips the toggle");
                expect(static_cast<juce::Component&>(compOn->getToggle()).keyPressed(juce::KeyPress(juce::KeyPress::returnKey)));
                expect((parameter->getValue() > 0.5f) == before, "Return flips it back");
            }

            auto* style = panel.findControl(pid::compStyle);
            expect(style != nullptr && style->getShape() == BoundControl::Shape::choice, "precondition: a choice");
            if (style != nullptr)
            {
                auto* parameter = style->getParameter();
                const int before = juce::roundToInt(parameter->convertFrom0to1(parameter->getValue()));
                const auto key = before + 1 < parameter->getNumSteps() ? juce::KeyPress::downKey : juce::KeyPress::upKey;
                expect(style->getCombo().keyPressed(juce::KeyPress(key)), "arrows are handled");
                const int after = juce::roundToInt(parameter->convertFrom0to1(parameter->getValue()));
                expectEquals(std::abs(after - before), 1, "an arrow moves the choice by one");
            }

            // A placeholder ignores the keyboard.
            umbriel::ui::UiModel without(processor, [&processor](const juce::String& id) -> juce::RangedAudioParameter*
                                         { return id == pid::compAmount ? nullptr : processor.parameters.getParameter(id); });
            umbriel::ui::MainPanel placeholderPanel(without);
            if (auto* placeholder = placeholderPanel.findControl(pid::compAmount))
                expect(!placeholder->getSlider().keyPressed(juce::KeyPress(juce::KeyPress::upKey)),
                       "a disabled placeholder ignores keys");
        }
        processor.removeListener(&gestures);
    }

    // The theme's LookAndFeel with focus forced onto one component: the OS may not focus a window on a headless machine.
    class ForcedFocus : public umbriel::ui::ThemeLookAndFeel
    {
    public:
        using ThemeLookAndFeel::ThemeLookAndFeel;
        bool showsFocusRing(juce::Component& component) const override { return &component == focused; }
        juce::Component* focused = nullptr;
    };

    void focusRing()
    {
        namespace pid = umbriel::params;
        beginTest("Keyboard focus draws the theme's focus ring on knobs, toggles, choices and buttons");
        UmbrielProcessor processor;
        umbriel::ui::UiModel model(processor);
        umbriel::ui::MainPanel panel(model);
        umbriel::ui::HeaderBar header(model);
        panel.setBounds(0, 0, umbriel::ui::MainPanel::preferredWidth, umbriel::ui::MainPanel::preferredHeight);
        header.setBounds(0, 0, umbriel::ui::MainPanel::preferredWidth, umbriel::ui::HeaderBar::height);

        std::vector<std::pair<juce::String, juce::Component*>> targets;
        // N3: Cab on is a choice box on Amp + Cab; Comp's Style shows as keys (its bound choice box is hidden).
        for (const auto* id : { pid::compAmount, pid::compOn, pid::cabPlacement })
            if (auto* control = panel.findControl(id))
                targets.push_back({ id, &control->getFocusTarget() });
        if (auto* style = panel.findControl(pid::compStyle))
            if (auto* keys = dynamic_cast<umbriel::ui::ChoiceKeys*>(style->getParentComponent()); keys != nullptr && keys->getNumKeys() > 0)
                targets.push_back({ "Comp Style key", &keys->getKey(0) });
        targets.push_back({ "Settings button", &header.getSettingsButton() });
        expectEquals((int) targets.size(), 5, "precondition: the targets exist");

        for (const auto variant : { umbriel::ui::ThemeVariant::light, umbriel::ui::ThemeVariant::dark })
        {
            ForcedFocus lookAndFeel(variant);
            const auto ring = umbriel::ui::tokensFor(variant)[umbriel::ui::Token::accentStrong];
            panel.setLookAndFeel(&lookAndFeel);
            header.setLookAndFeel(&lookAndFeel);
            for (auto& [name, target] : targets)
            {
                expect(target->getWidth() > 0 && target->getWantsKeyboardFocus(), name + ": precondition: laid out, focusable");
                lookAndFeel.focused = nullptr;
                const auto plain = target->createComponentSnapshot(target->getLocalBounds(), true, 2.0f);
                lookAndFeel.focused = target;
                const auto focused = target->createComponentSnapshot(target->getLocalBounds(), true, 2.0f);
                const int before = countPixels(plain, ring), after = countPixels(focused, ring);
                expectGreaterThan(after, before + 20, name + ": focus adds ring-coloured pixels (" + juce::String(before)
                                                          + " -> " + juce::String(after) + ")");
            }
            panel.setLookAndFeel(nullptr);
            header.setLookAndFeel(nullptr);
        }

        // The default seam follows real keyboard focus.
        juce::Component probe;
        umbriel::ui::ThemeLookAndFeel plainLookAndFeel;
        expect(!plainLookAndFeel.showsFocusRing(probe), "no ring without keyboard focus");
    }
};

AccessibilityTests accessibilityTests;
} // namespace
