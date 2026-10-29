// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The Standalone's application (compiled into the Standalone format only, via JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP).
// It is JUCE's StandaloneFilterApp plus the practice-rig parts (market G1): settings and autosaves in one folder,
// crash recovery, a notice when the saved audio device is missing, the device saved as soon as it changes, and
// one-click Safe DI and Tuner Mute in the title bar. The processor and editor are the same as the plugin's.

#include <juce_audio_plugin_client/juce_audio_plugin_client.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

#include "standalone/DeviceMemory.h"
#include "standalone/ParameterToggle.h"
#include "standalone/SessionAutosave.h"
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

class StandaloneWindow final : public juce::StandaloneFilterWindow, private juce::Timer, private juce::KeyListener
{
public:
    StandaloneWindow(const juce::String& title, std::unique_ptr<juce::StandalonePluginHolder> holder)
        : StandaloneFilterWindow(title,
                                 juce::LookAndFeel::getDefaultLookAndFeel().findColour(
                                     juce::ResizableWindow::backgroundColourId),
                                 std::move(holder))
    {
        setupSwitch(safeDiButton, params::safeDi, "Safe DI: bypass Comp and the amp capture (Ctrl+D)");
        setupSwitch(tunerMuteButton, params::tunerMute, "Mute the output while tuning (Ctrl+T)");
        Component::addChildComponent(notices);
        addKeyListener(this);
        refreshSwitches();
        startTimerHz(10);
    }

    ~StandaloneWindow() override { removeKeyListener(this); }

    void addNotice(const juce::String& notice)
    {
        notices.add(notice);
        resized();
        notices.toFront(false);
    }

    void resized() override
    {
        StandaloneFilterWindow::resized();
        const int buttonHeight = getTitleBarHeight() - 8;
        safeDiButton.setBounds(74, 6, 64, buttonHeight);
        tunerMuteButton.setBounds(142, 6, 84, buttonHeight);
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

private:
    void setupSwitch(juce::TextButton& button, const char* id, const juce::String& tooltip)
    {
        button.setTooltip(tooltip);
        button.onClick = [this, id]
        {
            if (auto* processor = getAudioProcessor())
                toggleSwitch(*processor, id);
            refreshSwitches();
        };
        Component::addAndMakeVisible(button);
    }

    void refreshSwitches()
    {
        auto* processor = getAudioProcessor();
        for (auto [button, id] : { std::pair { &safeDiButton, params::safeDi },
                                   std::pair { &tunerMuteButton, params::tunerMute } })
        {
            const bool exists = processor != nullptr && findParameter(*processor, id) != nullptr;
            button->setEnabled(exists);
            button->setToggleState(exists && isSwitchOn(*processor, id), juce::dontSendNotification);
        }
    }

    void timerCallback() override { refreshSwitches(); }

    bool keyPressed(const juce::KeyPress& key, juce::Component*) override
    {
        for (auto* button : { &safeDiButton, &tunerMuteButton })
        {
            const auto shortcut = button == &safeDiButton ? 'd' : 't';
            if (key == juce::KeyPress(shortcut, juce::ModifierKeys::commandModifier, 0))
            {
                button->onClick();
                return true;
            }
        }
        return false;
    }

    juce::TextButton safeDiButton { "Safe DI" };
    juce::TextButton tunerMuteButton { "Tuner Mute" };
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
