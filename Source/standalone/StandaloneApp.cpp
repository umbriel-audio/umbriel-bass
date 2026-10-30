// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The Standalone's application (compiled into the Standalone format only, via JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP).
// It is JUCE's StandaloneFilterApp plus the practice-rig parts (market G1): settings and autosaves in one folder,
// crash recovery, a notice when the saved audio device is missing, the device saved as soon as it changes, and
// one-click Safe DI, True DI and Tuner Mute in the title bar, and an input picker with a "no signal on this input"
// hint, laid out around the window title (TitleBarLayout.h). The processor and editor are the same as the plugin's.

#include <juce_audio_plugin_client/juce_audio_plugin_client.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

#include "standalone/DeviceMemory.h"
#include "standalone/InputPicker.h"
#include "standalone/ParameterToggle.h"
#include "standalone/SessionAutosave.h"
#include "standalone/TitleBarLayout.h"
#include "state/ParamIds.h"
#include "state/SessionState.h"

namespace umbriel::standalone
{
namespace
{
// Where JUCE's default standalone app kept its settings, copied over once so a device choice isn't lost.
juce::File legacySettingsFile()
{
    juce::PropertiesFile::Options options;
    options.applicationName = JucePlugin_Name;
    options.filenameSuffix = ".settings";
    options.osxLibrarySubFolder = "Application Support";
   #if JUCE_LINUX || JUCE_BSD
    options.folderName = "~/.config";
   #endif
    return options.getDefaultFile();
}

juce::File stateDirectoryFrom(const juce::String& commandLine)
{
    // --state-dir <folder>: keeps settings and autosaves out of the player's real folder (soak tests, debugging).
    const auto args = juce::StringArray::fromTokens(commandLine, true);
    const auto index = args.indexOf("--state-dir");
    if (index >= 0 && index + 1 < args.size())
        if (const auto path = args[index + 1].unquoted(); juce::File::isAbsolutePath(path))
            return juce::File(path);
    return SessionAutosave::defaultDirectory();
}

DeviceChoice currentDevice(juce::AudioDeviceManager& deviceManager)
{
    const auto setup = deviceManager.getAudioDeviceSetup();
    DeviceChoice choice { deviceManager.getCurrentAudioDeviceType(), setup.inputDeviceName, setup.outputDeviceName };
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        choice.sampleRate = device->getCurrentSampleRate();
        choice.bufferSize = device->getCurrentBufferSizeSamples();
    }
    return choice;
}
} // namespace

// A dismissible strip over the top of the editor for launch notices (recovery, device fallback).
class NoticeBar final : public juce::Component
{
public:
    NoticeBar()
    {
        text.setColour(juce::Label::textColourId, juce::Colours::black);
        text.setJustificationType(juce::Justification::centredLeft);
        dismiss.onClick = [this] { setVisible(false); };
        addAndMakeVisible(text);
        addAndMakeVisible(dismiss);
    }

    void add(const juce::String& notice)
    {
        if (notice.isEmpty())
            return;
        lines.add(notice);
        text.setText(lines.joinIntoString("\n"), juce::dontSendNotification);
        setVisible(true);
    }

    int preferredHeight() const { return 10 + 18 * juce::jmax(1, lines.size()); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colours::lightgoldenrodyellow);
        g.setColour(juce::Colours::darkgoldenrod);
        g.fillRect(getLocalBounds().removeFromBottom(1));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(5);
        dismiss.setBounds(r.removeFromRight(70).withSizeKeepingCentre(70, 22));
        text.setBounds(r);
    }

private:
    juce::StringArray lines;
    juce::Label text;
    juce::TextButton dismiss { "Dismiss" };
};

class StandaloneWindow final : public juce::StandaloneFilterWindow,
                               private juce::Timer,
                               private juce::KeyListener,
                               private juce::ChangeListener
{
public:
    StandaloneWindow(const juce::String& title, std::unique_ptr<juce::StandalonePluginHolder> holder)
        : StandaloneFilterWindow(title,
                                 juce::LookAndFeel::getDefaultLookAndFeel().findColour(
                                     juce::ResizableWindow::backgroundColourId),
                                 std::move(holder))
    {
        for (const auto& spec : titleBarSwitches)
        {
            auto button = std::make_unique<juce::TextButton>(spec.text);
            button->setTooltip(spec.tooltip);
            button->onClick = [this, id = spec.id]
            {
                if (auto* processor = getAudioProcessor())
                    toggleSwitch(*processor, id);
                refreshSwitches();
            };
            Component::addAndMakeVisible(*button);
            switches.push_back(std::move(button));
        }

        inputPicker.setTitle("Input");
        inputPicker.setTooltip("The interface input your bass is plugged into");
        inputPicker.onChange = [this] { applyInputChoice(); };
        Component::addAndMakeVisible(inputPicker);
        signalHint.setColour(juce::Label::textColourId, juce::Colours::orange);
        signalHint.setFont(juce::FontOptions(hintFontHeight));
        signalHint.setMinimumHorizontalScale(0.7f); // squeezes rather than spilling when the window is narrow
        Component::addChildComponent(signalHint);

        Component::addChildComponent(notices);
        addKeyListener(this);
        if (pluginHolder != nullptr)
            pluginHolder->deviceManager.addChangeListener(this);
        refreshSwitches();
        refreshInputs();
        resized(); // the base class laid out its title bar before these controls existed
        startTimerHz(10);
    }

    ~StandaloneWindow() override
    {
        stopTimer();
        if (pluginHolder != nullptr)
            pluginHolder->deviceManager.removeChangeListener(this);
        removeKeyListener(this);
    }

    void addNotice(const juce::String& notice)
    {
        notices.add(notice);
        resized();
        notices.toFront(false);
    }

    void resized() override
    {
        StandaloneFilterWindow::resized();
        layoutTitleBarControls();
        if (auto* content = getContentComponent())
        {
            // Below JUCE's own "input is muted" strip, if it's showing: over the top of the editor.
            auto area = content->getBounds();
            if (auto* processor = getAudioProcessor())
                if (auto* editor = processor->getActiveEditor();
                    editor != nullptr && editor->getParentComponent() == content)
                    area.removeFromTop(editor->getY());
            notices.setBounds(area.withHeight(notices.preferredHeight()));
        }
    }

    // DocumentWindow::paint centres the title between the window buttons, which put it under the switches and the
    // picker; this draws it (with the same LookAndFeel call) only in the space the title-bar layout left for it.
    void paint(juce::Graphics& g) override
    {
        juce::ResizableWindow::paint(g);
        const auto bar = getTitleBarArea();
        if (bar.isEmpty())
            return;
        juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(bar);
        g.setOrigin(bar.getPosition());
        const auto space = titleLayout.titleSpace.translated(-bar.getX(), 0);
        // Hidden title: a title space past the bar's right edge, so the bar is filled but no text lands in the clip.
        const int spaceX = titleLayout.titleShown ? space.getX() : bar.getWidth() + 1;
        getLookAndFeel().drawDocumentWindowTitleBar(*this, g, bar.getWidth(), bar.getHeight(), spaceX,
                                                    juce::jmax(1, space.getWidth()), nullptr, false);
    }

private:
    void layoutTitleBarControls()
    {
        TitleBarInput in;
        in.windowWidth = getWidth();
        in.titleBarHeight = getTitleBarHeight();
        const int buttonHeight = juce::jmax(0, in.titleBarHeight - 8);
        for (auto& button : switches)
            in.switchWidths.push_back(button->getBestWidthForHeight(buttonHeight) + 4);
        in.windowButtonsLeft = getWidth();
        for (auto* button : { getCloseButton(), getMinimiseButton(), getMaximiseButton() })
            if (button != nullptr && button->getX() > getWidth() / 2)
                in.windowButtonsLeft = juce::jmin(in.windowButtonsLeft, button->getX());
        in.titleTextWidth = titleTextWidthFor(getName(), in.titleBarHeight);
        in.hintShown = signalHint.isVisible();
        in.hintWidth = hintWidthFor(signalHint.getText());

        titleLayout = layoutTitleBar(in);
        for (size_t i = 0; i < switches.size(); ++i)
            switches[i]->setBounds(titleLayout.switches[i]);
        inputPicker.setBounds(titleLayout.picker);
        signalHint.setBounds(titleLayout.hint);
        repaint(getTitleBarArea());
    }

    void refreshSwitches()
    {
        auto* processor = getAudioProcessor();
        for (size_t i = 0; i < switches.size(); ++i)
        {
            const auto* id = titleBarSwitches[i].id;
            const bool exists = processor != nullptr && findParameter(*processor, id) != nullptr;
            switches[i]->setEnabled(exists);
            switches[i]->setToggleState(exists && isSwitchOn(*processor, id), juce::dontSendNotification);
        }
    }

    // The current device's input channels, with the one the plugin hears selected.
    void refreshInputs()
    {
        juce::StringArray names;
        int selected = -1;
        if (pluginHolder != nullptr)
            if (auto* device = pluginHolder->deviceManager.getCurrentAudioDevice())
            {
                names = device->getInputChannelNames();
                selected = InputPicker::selectedChannel(pluginHolder->deviceManager.getAudioDeviceSetup(),
                                                        names.size());
            }
        const auto items = InputPicker::itemsFor(names);
        if (items != inputItems)
        {
            inputItems = items;
            inputPicker.clear(juce::dontSendNotification);
            inputPicker.addItemList(items, 1);
        }
        inputPicker.setEnabled(!items.isEmpty());
        inputPicker.setTextWhenNothingSelected(items.isEmpty() ? "No input" : "Pick an input");
        if (selected != selectedInput)
            silence.reset();
        selectedInput = selected;
        inputPicker.setSelectedItemIndex(selected, juce::dontSendNotification);
    }

    void applyInputChoice()
    {
        if (pluginHolder == nullptr)
            return;
        auto& deviceManager = pluginHolder->deviceManager;
        auto setup = deviceManager.getAudioDeviceSetup();
        if (!InputPicker::select(setup, inputPicker.getSelectedItemIndex(), inputItems.size()))
            return;
        // Opens the channel; the device manager's change message makes the app save the setup with the device.
        if (const auto error = deviceManager.setAudioDeviceSetup(setup, true); error.isNotEmpty())
            addNotice("Couldn't switch the input: " + error);
        silence.reset();
        refreshInputs();
    }

    void changeListenerCallback(juce::ChangeBroadcaster*) override { refreshInputs(); }

    void timerCallback() override
    {
        refreshSwitches();
        if (pluginHolder == nullptr)
            return;
        auto& deviceManager = pluginHolder->deviceManager;
        auto* device = deviceManager.getCurrentAudioDevice();
        const bool running = device != nullptr && device->isPlaying() && selectedInput >= 0;
        if (running && inputLevel == nullptr)
            inputLevel = deviceManager.getInputLevelGetter();
        const double level = inputLevel != nullptr ? inputLevel->getCurrentLevel() : 0.0;
        const bool show = silence.update(level, running, juce::Time::currentTimeMillis());
        const auto text = show ? SilenceWatcher::hintFor(selectedInput) : signalHint.getText();
        if (signalHint.isVisible() != show || text != signalHint.getText())
        {
            signalHint.setText(text, juce::dontSendNotification);
            signalHint.setVisible(show);
            layoutTitleBarControls(); // the hint takes title space while it shows
        }
    }

    bool keyPressed(const juce::KeyPress& key, juce::Component*) override
    {
        for (size_t i = 0; i < switches.size(); ++i)
            if (key == juce::KeyPress(titleBarSwitches[i].shortcut, juce::ModifierKeys::commandModifier, 0))
            {
                if (switches[i]->isEnabled())
                    switches[i]->onClick();
                return true;
            }
        return false;
    }

    std::vector<std::unique_ptr<juce::TextButton>> switches;
    juce::ComboBox inputPicker;
    juce::StringArray inputItems;
    int selectedInput = -1;
    juce::Label signalHint;
    TitleBarLayout titleLayout;
    SilenceWatcher silence;
    juce::AudioDeviceManager::LevelMeter::Ptr inputLevel;
    NoticeBar notices;
    juce::TooltipWindow tooltips { this };
};

class StandaloneApp final : public juce::JUCEApplication, private juce::Timer, private juce::ChangeListener
{
public:
    const juce::String getApplicationName() override { return JucePlugin_Name; }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    // One instance: two would fight over the audio device and the crash-recovery marker.
    bool moreThanOneInstanceAllowed() override { return false; }

    void anotherInstanceStarted(const juce::String&) override
    {
        if (window != nullptr)
            window->toFront(true);
    }

    void initialise(const juce::String& commandLine) override
    {
        const auto directory = stateDirectoryFrom(commandLine);
        directory.createDirectory();

        const auto settingsFile = directory.getChildFile("settings.xml");
        if (!settingsFile.existsAsFile() && legacySettingsFile().existsAsFile())
            legacySettingsFile().copyFileTo(settingsFile);
        juce::PropertiesFile::Options options;
        options.applicationName = JucePlugin_Name;
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        options.millisecondsBeforeSaving = 1000;
        settings = std::make_unique<juce::PropertiesFile>(settingsFile, options);

        autosave = std::make_unique<SessionAutosave>(directory, [](const juce::MemoryBlock& blob)
        {
            state::Session session;
            return state::readBlob(blob.getData(), (int) blob.getSize(), session);
        });
        const auto plan = autosave->beginSession();
        recovering = plan.action == RecoveryPlan::Action::restore;
        // After an unclean exit, don't let JUCE restore the session saved at the last quit: the autosave is newer,
        // and if there's none (or the last recovery crashed) defaults are the safe start.
        if (plan.action != RecoveryPlan::Action::none)
            settings->removeValue("filterState");

        const auto savedDevice = settings->getXmlValue("audioSetup");
        auto holder = std::make_unique<juce::StandalonePluginHolder>(settings.get(), false);
        if (recovering && holder->processor != nullptr)
        {
            const auto& recovered = plan.autosave->state;
            holder->processor->setStateInformation(recovered.getData(), (int) recovered.getSize());
        }

        auto& deviceManager = holder->deviceManager;
        const auto device = assessDeviceRestore(savedDevice.get(), currentDevice(deviceManager),
                                                deviceManager.getCurrentAudioDevice() != nullptr);
        deviceManager.addChangeListener(this);

        if (juce::Desktop::getInstance().getDisplays().displays.isEmpty())
        {
            headlessHolder = std::move(holder); // no display (as in JUCE's app): play without a window
        }
        else
        {
            window = std::make_unique<StandaloneWindow>(getApplicationName(), std::move(holder));
            window->addNotice(plan.notice());
            window->addNotice(device.notice);
            window->setVisible(true);
        }

        launchedAtMs = juce::Time::currentTimeMillis();
        startTimer(1000);
    }

    void shutdown() override
    {
        stopTimer();
        juce::MemoryBlock state;
        if (auto* holder = getHolder(); holder != nullptr && holder->processor != nullptr)
            holder->processor->getStateInformation(state);

        // The running marker goes last: if closing the audio driver hangs or crashes, the next launch recovers the
        // autosave flushed here rather than the session settings.xml held from the previous clean exit.
        shutDownCleanly(*autosave, state, juce::Time::currentTimeMillis(), [this]
        {
            if (auto* holder = getHolder())
            {
                holder->deviceManager.removeChangeListener(this);
                holder->savePluginState();
            }
            // On disk before the risky teardown, not only after it (quit() stops the settings' save timer).
            bool saved = settings->saveIfNeeded();
            headlessHolder = nullptr;
            window = nullptr; // closes the audio device; the holder also saves the device setup into settings
            saved = settings->saveIfNeeded() && saved;
            return saved;
        });
    }

    void systemRequestedQuit() override
    {
        if (auto* holder = getHolder())
            holder->savePluginState();

        if (juce::ModalComponentManager::getInstance()->cancelAllModalComponents())
            juce::Timer::callAfterDelay(100, []
            {
                if (auto* app = juce::JUCEApplicationBase::getInstance())
                    app->systemRequestedQuit();
            });
        else
            quit();
    }

private:
    void timerCallback() override
    {
        auto* holder = getHolder();
        auto* processor = holder != nullptr ? holder->processor.get() : nullptr;
        if (processor == nullptr)
            return;

        juce::MemoryBlock state;
        processor->getStateInformation(state);
        const auto now = juce::Time::currentTimeMillis();
        autosave->tick(state, now);

        if (recovering && now - launchedAtMs >= SessionAutosave::stableAfterMs)
        {
            recovering = false;
            autosave->markSessionStable();
        }
    }

    // The player picked another device (or JUCE reopened one): save it now, not only at a clean exit.
    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        if (auto* holder = getHolder())
            holder->saveAudioDeviceState();
        settings->saveIfNeeded();
    }

    juce::StandalonePluginHolder* getHolder() const
    {
        return window != nullptr ? window->pluginHolder.get() : headlessHolder.get();
    }

    std::unique_ptr<juce::PropertiesFile> settings;
    std::unique_ptr<SessionAutosave> autosave;
    std::unique_ptr<StandaloneWindow> window;
    std::unique_ptr<juce::StandalonePluginHolder> headlessHolder;
    bool recovering = false;
    juce::int64 launchedAtMs = 0;
};
} // namespace umbriel::standalone

JUCE_CREATE_APPLICATION_DEFINE(umbriel::standalone::StandaloneApp)
