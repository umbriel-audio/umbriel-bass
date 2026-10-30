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
        int interactive = checkTree(*editor, "main panel");
        int bound = checkBoundControls(*editor, "main panel");
        for (int i = 0; i < panel.getNumDrawers(); ++i)
        {
            panel.toggleDrawer(i);
            interactive += checkTree(*editor, panel.getDrawerTitle(i));
            bound += checkBoundControls(*editor, panel.getDrawerTitle(i));
            panel.toggleDrawer(i);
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
        beginTest("Tab visits every control, in signal order: header, Input, Comp, Split, Amp, EQ, Output, drawer");
        UmbrielProcessor processor;
        WindowedEditor host(processor);
        auto* editor = host.editor.get();
        expect(editor != nullptr);
        if (editor == nullptr)
            return;
        auto& panel = editor->getMainPanel();

        const auto checkOrder = [&](const juce::String& where, int openDrawer)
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
            expect(indexOf(&editor->getHeader().getSettingsButton()) >= 0, where + ": Settings is reachable");

            const juce::StringArray moduleOrder { "Input", "Comp", "Split", "Amp", "EQ", "Output" };
            std::vector<int> firstIndex((size_t) moduleOrder.size() + 1, -1);
            int checked = 0, previousInModule = -1;
            juce::String previousModule;
            for (auto* control : panel.getControls())
            {
                auto* module = dynamic_cast<umbriel::ui::ModulePanel*>(control->getParentComponent());
                if (module == nullptr || !module->isVisible() || !control->isEnabled())
                    continue;
                const int index = indexOf(&control->getFocusTarget());
                expect(index >= 0, where + ": " + control->getParameterId() + " can't be reached with Tab");
                if (index < 0)
                    continue;
                ++checked;
                expect(index > indexOf(&editor->getHeader().getSettingsButton()),
                       where + ": " + control->getParameterId() + " comes before the header");
                const int moduleIndex = moduleOrder.contains(module->getTitleText())
                                            ? moduleOrder.indexOf(module->getTitleText())
                                            : moduleOrder.size(); // the open drawer
                if (firstIndex[(size_t) moduleIndex] < 0)
                    firstIndex[(size_t) moduleIndex] = index;
                if (module->getTitleText() == previousModule)
                    expect(index > previousInModule, where + ": " + control->getParameterId()
                                                         + " is out of order within " + previousModule);
                previousModule = module->getTitleText();
                previousInModule = index;
            }
            expectGreaterThan(checked, 15, where + ": precondition: controls were checked");
            for (size_t m = 1; m < firstIndex.size(); ++m)
                if (firstIndex[m] >= 0 && firstIndex[m - 1] >= 0)
                    expect(firstIndex[m] > firstIndex[m - 1],
                           where + ": " + (m < (size_t) moduleOrder.size() ? moduleOrder[(int) m] : juce::String("the drawer"))
                               + " comes before " + moduleOrder[(int) m - 1]);
            if (openDrawer >= 0)
                expect(firstIndex.back() > firstIndex[(size_t) moduleOrder.size() - 1], where + ": the drawer comes last");
        };

        checkOrder("main panel", -1);
        for (int i = 0; i < panel.getNumDrawers(); ++i)
        {
            panel.toggleDrawer(i);
            checkOrder(panel.getDrawerTitle(i), i);
            panel.toggleDrawer(i);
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
        for (const auto* id : { pid::compAmount, pid::compOn, pid::compStyle })
            if (auto* control = panel.findControl(id))
                targets.push_back({ id, &control->getFocusTarget() });
        targets.push_back({ "Settings button", &header.getSettingsButton() });
        expectEquals((int) targets.size(), 4, "precondition: the targets exist");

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
