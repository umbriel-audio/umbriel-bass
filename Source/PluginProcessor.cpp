// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
// Same reference loudness the official NAM plugin normalises to.
constexpr float targetLoudnessDb = -18.0f;
constexpr int qualityFull = 0;

// Registry index of a parameter ID, resolved at compile time.
consteval size_t at(const char* id)
{
    const int index = umbriel::params::indexOf(id);
    if (index < 0)
        throw "unknown parameter ID"; // a compile error in a consteval context
    return (size_t) index;
}
} // namespace

UmbrielProcessor::UmbrielProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::mono(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "UmbrielBass", createParameterLayout())
{
    for (size_t i = 0; i < umbriel::params::registry.size(); ++i)
    {
        paramValues[i] = parameters.getRawParameterValue(umbriel::params::registry[i].id);
        jassert(paramValues[i] != nullptr);
    }

    // N14b: the selected bass profile, before the engine is prepared so it starts at the calibrated levels.
    applyCalibrationLevels(ActiveCalibration {});
    reloadBassProfile();

    // Ready for loads before the host calls prepareToPlay; models are prepared at the engine rate.
    scratch.assign((size_t) currentBlockSize, 0.0f);
    engine.prepare(currentSampleRate, currentBlockSize, currentParameters());

    // N11b: Level lock renders on its own thread; a result for a capture (or settings) since replaced is dropped.
    levelLockWorker = std::make_unique<engine::levellock::Worker>(
        [this](const engine::LevelLockGains& gains, int generation)
        {
            const std::lock_guard<std::mutex> lock(levelLockMutex);
            if (generation == levelLockGeneration)
                engine.setLevelLockGains(gains);
        });

    // N13: switching Phase rotate or Fine delay to Manual (on the message thread) seeds it from the auto value.
    parameters.addParameterListener(umbriel::params::alignRotateAuto, &alignAutoListener);
    parameters.addParameterListener(umbriel::params::alignDelayAuto, &alignAutoListener);
    // N33W: a player's Sound pick (a gesture) loads that Sound's knobs.
    parameters.getParameter(umbriel::params::envSound)->addListener(&envSoundGestureListener);

    // N13: auto-align fits on its own thread; a fit for a capture (or settings) since replaced is dropped.
    alignWorker = std::make_unique<engine::autoalign::Worker>(
        [this](const engine::autoalign::Table& table, int generation, const juce::String& reason)
        {
            const std::lock_guard<std::mutex> lock(alignMutex);
            if (generation != alignGeneration)
                return;
            alignMeasuring = false;
            alignFitted = alignSubmitted; // this generation's inputs
            alignHasFitted = true;
            setAlignTableLocked(table, reason);
        });

    // Slimmable size changes and model resets after a NaN aren't real-time safe, so they're applied from the
    // message thread, which also deletes the instances the audio thread has retired and runs the tuner (~30 Hz).
    startTimerHz(30);
}

UmbrielProcessor::~UmbrielProcessor()
{
    stopTimer();
    parameters.removeParameterListener(umbriel::params::alignRotateAuto, &alignAutoListener); // N13
    parameters.removeParameterListener(umbriel::params::alignDelayAuto, &alignAutoListener);
    parameters.getParameter(umbriel::params::envSound)->removeListener(&envSoundGestureListener); // N33W
}

juce::AudioProcessorValueTreeState::ParameterLayout UmbrielProcessor::createParameterLayout()
{
    using namespace juce;
    using umbriel::params::Kind;
    AudioProcessorValueTreeState::ParameterLayout layout;

    // Built from the registry (state/ParamIds.h), in registry order, which hosts see as parameter order.
    for (const auto& spec : umbriel::params::registry)
    {
        const ParameterID id { spec.id, spec.versionHint };
        switch (spec.kind)
        {
            case Kind::floating:
                layout.add(std::make_unique<AudioParameterFloat>(
                    id, spec.name, NormalisableRange<float>(spec.minValue, spec.maxValue, spec.step, spec.skew),
                    spec.defaultValue, AudioParameterFloatAttributes().withLabel(spec.unit)));
                break;
            case Kind::boolean:
                layout.add(std::make_unique<AudioParameterBool>(id, spec.name, spec.defaultValue > 0.5f));
                break;
            case Kind::choice:
                layout.add(std::make_unique<AudioParameterChoice>(id, spec.name, umbriel::params::choiceNames(spec),
                                                                  juce::roundToInt(spec.defaultValue)));
                break;
        }
    }
    return layout;
}

bool UmbrielProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    const auto monoOrStereo = [](const juce::AudioChannelSet& set)
    { return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo(); };
    return monoOrStereo(in) && monoOrStereo(out);
}

void UmbrielProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    {
        // Audio isn't running during prepareToPlay; the lock only keeps a misbehaving host's processBlock out.
        const juce::SpinLock::ScopedLockType lock(prepareLock);

        currentSampleRate = sampleRate;
        currentBlockSize = juce::jmax(1, samplesPerBlock);
        scratch.assign((size_t) currentBlockSize, 0.0f);
        // U4 readouts: the load starts at 0 for the new settings.
        loadMeasurer.reset(currentSampleRate, currentBlockSize);
        readoutHostRate.store(currentSampleRate, std::memory_order_relaxed);

        // Settles pending swaps and re-prepares the slots' models; one that can't run at the new settings is
        // dropped rather than letting the exception reach the host. Gains start at the current settings.
        engine.prepare(currentSampleRate, currentBlockSize, currentParameters());
        model = engine.getSlot(engine::Engine::SlotId::amp).getActiveModel();
        ir = engine.getSlot(engine::Engine::SlotId::cab).getActiveModel();
    }

    updateLatency();
}

engine::Engine::Parameters UmbrielProcessor::currentParameters() const
{
    namespace ids = umbriel::params;
    using juce::Decibels;
    engine::Engine::Parameters p;
    p.inputGain = Decibels::decibelsToGain(value(at(ids::input)));
    p.outputGain = Decibels::decibelsToGain(value(at(ids::output)));
    p.normalize = flag(at(ids::normalize));
    p.cabEnabled = flag(at(ids::irEnabled));
    // N14b: the active bass profile (uncalibrated: the blocks' own defaults, so nothing changes).
    p.calibrationGain = calibrationGainLinear.load(std::memory_order_relaxed);
    for (size_t i = 0; i < p.loudestNoteDb.size(); ++i)
    {
        p.loudestNoteDb[i] = calibratedLoudestDb[i].load(std::memory_order_relaxed);
        p.typicalDb[i] = calibratedTypicalDb[i].load(std::memory_order_relaxed);
    }
    p.loudestNoteLowDb = calibratedLowDb.load(std::memory_order_relaxed);

    const auto hpf = (size_t) juce::jlimit(0, (int) ids::subHpfHz.size() - 1, juce::roundToInt(value(at(ids::subHpf))));
    p.subHpfHz = ids::subHpfHz[hpf];

    auto& c = p.comp;
    c.enabled = flag(at(ids::compOn));
    c.amountDb = value(at(ids::compAmount));
    c.style = juce::roundToInt(value(at(ids::compStyle)));
    c.mix = 0.01f * value(at(ids::compMix));
    c.lowGuard = flag(at(ids::compLowGuard));
    c.lowGuardHz = value(at(ids::compLowGuardHz));
    c.ratio = value(at(ids::compRatio));
    c.kneeDb = value(at(ids::compKnee));
    c.attackMs = value(at(ids::compAttack));
    c.releaseMs = value(at(ids::compRelease));
    c.autoRelease = flag(at(ids::compAutoRelease));
    c.sidechainListen = flag(at(ids::compScListen));
    c.autoGain = flag(at(ids::compAutoGain));
    c.outputDb = value(at(ids::compOutput));

    using Corner = umbriel::dsp::BassEq::BassCorner;
    auto& eq = p.eq;
    eq.enabled = flag(at(ids::eqOn));
    const int corner = juce::roundToInt(value(at(ids::eqBassFreq)));
    eq.bassCorner = corner == 0 ? Corner::hz40 : corner == 2 ? Corner::hz100 : Corner::hz80;
    eq.bassDb = value(at(ids::eqBass));
    eq.lowMidDb = value(at(ids::eqLowMid));
    eq.lowMidHz = value(at(ids::eqLowMidFreq));
    eq.lowMidQ = value(at(ids::eqLowMidQ));
    eq.highMidDb = value(at(ids::eqHighMid));
    eq.highMidHz = value(at(ids::eqHighMidFreq));
    eq.highMidQ = value(at(ids::eqHighMidQ));
    eq.trebleDb = value(at(ids::eqTreble));

    auto& g = p.gate;
    g.enabled = flag(at(ids::gateOn));
    g.thresholdDb = value(at(ids::gateThreshold));
    g.hysteresisDb = value(at(ids::gateHysteresis));
    g.releaseMs = value(at(ids::gateRelease));
    g.rangeDb = value(at(ids::gateRange));

    p.limiterEnabled = flag(at(ids::limiterOn));
    p.mute = flag(at(ids::outputMute));
    p.tunerMute = flag(at(ids::tunerMute));
    p.tunerReferenceHz = value(at(ids::tunerReference));
    p.safeDi = flag(at(ids::safeDi));
    p.bypassInputFilters = inputFiltersBypassed.load();

    // N11: split amp and True DI.
    auto& s = p.split;
    s.splitHz = value(at(ids::splitFreq));
    s.lr4 = juce::roundToInt(value(at(ids::splitSlope))) == 1;
    s.overlapOct = value(at(ids::splitOverlap));
    s.cleanGain = ids::bandLevelGain(value(at(ids::cleanLevel)));
    s.ampGain = ids::bandLevelGain(value(at(ids::ampLevel)));
    s.lowGluePercent = value(at(ids::lowGlue));
    s.driveDb = value(at(ids::drive));
    s.gruntDb = value(at(ids::grunt));
    s.attackDb = value(at(ids::attack));
    s.cabWholeRig = juce::roundToInt(value(at(ids::cabPlacement))) == 1;
    s.fizzAuto = flag(at(ids::fizzAuto));
    s.fizzHz = value(at(ids::fizzFreq));
    p.trueDi = flag(at(ids::trueDi));
    p.captureFullRange = captureFullRange.load();

    // N11b: modes and Level lock.
    s.mode = static_cast<engine::Mode>(juce::jlimit(0, 3, juce::roundToInt(value(at(ids::mode)))));
    s.blend = 0.01f * value(at(ids::blend));
    s.levelLock = flag(at(ids::levelLock));
    const float lpfHz = value(at(ids::cleanLpf));
    s.cleanLpfOn = lpfHz < ids::cleanLpfOffHz;
    s.cleanLpfHz = juce::jmin(lpfHz, 1000.0f);
    const float hpfHz = value(at(ids::ampHpf));
    s.ampHpfOn = hpfHz > ids::ampHpfOffHz;
    s.ampHpfHz = juce::jmax(hpfHz, 30.0f);

    // N13: the manual Phase controls.
    auto& a = s.align;
    a.polarity = juce::jlimit(0, 2, juce::roundToInt(value(at(ids::alignPolarity))));
    a.rotateAuto = flag(at(ids::alignRotateAuto));
    a.rotateDeg = value(at(ids::alignRotate));
    a.delayAuto = flag(at(ids::alignDelayAuto));
    a.delayMs = value(at(ids::alignDelay));

    // N33W: the envelope filter (16 §5) and Translate (15 §4.9).
    {
        namespace envf = umbriel::dsp::envf;
        auto& e = p.env;
        e.enabled = flag(at(ids::envOn));
        e.detectorAfterComp = juce::roundToInt(value(at(ids::envDetector))) == 1;
        auto& es = e.settings;
        es.sound = static_cast<envf::Sound>(juce::jlimit(0, 3, juce::roundToInt(value(at(ids::envSound)))));
        es.voicing = juce::roundToInt(value(at(ids::envVoice))) == 1 ? envf::Voicing::bandPass : envf::Voicing::lowPass;
        es.slope = juce::roundToInt(value(at(ids::envPoles))) == 1 ? envf::Slope::bright : envf::Slope::deep;
        es.response = static_cast<envf::Response>(juce::jlimit(0, 2, juce::roundToInt(value(at(ids::envResponse)))));
        es.attackMs = value(at(ids::envAttack));
        es.releaseMs = value(at(ids::envRelease));
        es.direction = juce::roundToInt(value(at(ids::envDirection))) == 1 ? envf::Direction::down : envf::Direction::up;
        es.sweepOct = value(at(ids::envSweep));
        es.cutoffHz = value(at(ids::envCutoff));
        es.resonance = value(at(ids::envResonance));
        es.mix = 0.01 * value(at(ids::envMix));
        es.saturation = 0.01 * value(at(ids::envSaturation));
        es.bassKeep = 0.01 * value(at(ids::envBassKeep));
        es.sensitivityDb = value(at(ids::envSensitivity));
        es.curve = juce::roundToInt(value(at(ids::envCurve))) == 1 ? envf::Curve::even : envf::Curve::classic;
        const float lowCut = value(at(ids::envDetectorHpf));
        es.detectorLowCutHz = lowCut < ids::envDetectorHpfOffHz ? 0.0 : (double) lowCut;
        es.outputDb = value(at(ids::envOutput));
        e.calibration = getEnvelopeCalibration();

        auto& t = p.translate;
        t.amount = 0.01f * value(at(ids::translateAmount));
        t.rangeHighHz = value(at(ids::translateRange));
        t.character = 0.01f * value(at(ids::translateCharacter));
    }
    return p;
}

void UmbrielProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numInputs = getTotalNumInputChannels();
    const int numSamples = buffer.getNumSamples();
    const juce::SpinLock::ScopedTryLockType lock(prepareLock);
    if (numInputs == 0 || !lock.isLocked())
    {
        buffer.clear();
        return;
    }
    if (numSamples <= 0)
        return;
    // U4 readouts: times this block against its real-time budget (two clock reads and a try-lock; no allocation).
    const juce::AudioProcessLoadMeasurer::ScopedTimer loadTimer(loadMeasurer, numSamples);

    const auto parameters = currentParameters();

    // Hosts may occasionally exceed the block size given to prepareToPlay, so work in chunks.
    for (int start = 0; start < numSamples; start += currentBlockSize)
    {
        const int n = juce::jmin(currentBlockSize, numSamples - start);
        float* mono = scratch.data();

        // Bass is mono: sum to mono if the host gives us a stereo input.
        const float* left = buffer.getReadPointer(0, start);
        const float* right = numInputs > 1 ? buffer.getReadPointer(1, start) : nullptr;
        for (int i = 0; i < n; ++i)
            mono[i] = right != nullptr ? 0.5f * (left[i] + right[i]) : left[i];

        engine.process(mono, n, parameters);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.copyFrom(ch, start, mono, n);
    }
}

static_assert(umbriel::state::ModelStore::maxFileBytes == NamModel::Limits::maxFileBytes,
              "the model store and the loader must agree on the largest model file");

juce::String UmbrielProcessor::loadFile(Slot slot, const juce::File& file, const juce::String& source)
{
    return loadFileWithIds(slot, file, source, 0, 0);
}

juce::String UmbrielProcessor::loadFileWithIds(Slot slot, const juce::File& file, const juce::String& source,
                                               juce::int64 toneId, juce::int64 modelId)
{
    namespace state = umbriel::state;
    // The reference is complete (hash and source) before the model is installed, and installed with it.
    const auto sha = state::ModelStore::hashFile(file);
    state::ModelReference reference { file.getFullPathName(), sha, file.getFileName() };
    reference.source = source.isNotEmpty() ? source : juce::String(state::sources::local);
    // A file the store knows by another source (TONE3000) stays that, whatever this load says: never embedded.
    if (const auto recorded = state::ModelStore::isValidSha256(sha) ? modelStore.info(sha).source : juce::String();
        recorded.isNotEmpty() && recorded != state::sources::local)
        reference.source = recorded;
    if (reference.source == state::sources::tone3000) // N22: what makes the reference recoverable
    {
        reference.toneId = toneId;
        reference.modelId = modelId;
    }

    const PendingReference pending { { reference, state::SlotStatus::loaded, state::ModelOrigin::path, {} }, sha };
    if (const auto error = installFile(slot, file, &pending); error.isNotEmpty())
        return error;

    // Copied into the store once it plays, so the session finds it after the original moves. A store that can't be
    // written doesn't stop the model playing; the reference already carries the file's own hash.
    modelStore.importFile(file, reference.source);
    return {};
}

juce::String UmbrielProcessor::installFile(Slot slot, const juce::File& file, const PendingReference* pending)
{
    std::unique_ptr<NamModel> loaded;
    try
    {
        loaded = NamModel::load(file);
    }
    catch (const std::exception& e)
    {
        return file.getFileName() + ": " + e.what();
    }
    return installModel(slot, std::move(loaded), pending);
}

juce::String UmbrielProcessor::loadModel(Slot slot, std::unique_ptr<NamModel> loaded)
{
    return installModel(slot, std::move(loaded), nullptr);
}

juce::String UmbrielProcessor::loadModel(Slot slot, std::unique_ptr<NamModel> loaded,
                                         std::unique_ptr<NamModel> shadow)
{
    return installModel(slot, std::move(loaded), nullptr, std::move(shadow));
}

juce::String UmbrielProcessor::loadModel(Slot slot, std::unique_ptr<NamModel> loaded,
                                         std::unique_ptr<NamModel> levelLockShadow, std::unique_ptr<NamModel> alignShadow)
{
    return installModel(slot, std::move(loaded), nullptr, std::move(levelLockShadow), std::move(alignShadow));
}

juce::String UmbrielProcessor::installModel(Slot slot, std::unique_ptr<NamModel> loaded, const PendingReference* pending,
                                            std::unique_ptr<NamModel> shadow, std::unique_ptr<NamModel> alignShadow)
{
    if (loaded == nullptr)
        return "No model";

    {
        std::lock_guard<std::mutex> guard(loadMutex);
        engine.reapRetired();
        try
        {
            const auto& spec = engine.getSpec();
            loaded->prepare(spec.sampleRate, spec.maxBlockSize);
            if (slot == Slot::model)
                applyQuality(*loaded);
        }
        catch (const std::exception& e)
        {
            return loaded->getFile().getFileName() + ": " + e.what();
        }

        const auto* installed = loaded.get();
        publish(slot, std::move(loaded), pending);
        // N13 (first, so Level lock renders with this capture's correction): a new capture is measured (it plays
        // uncorrected meanwhile); a new cab is picked up by the timer.
        if (slot == Slot::model)
            startAutoAlign(*installed, std::move(alignShadow));
        else
            setAutoAlignCab(installed, std::move(alignShadow));
        if (slot == Slot::model)
            startLevelLock(*installed, std::move(shadow));
        else
            setLevelLockCab(*installed, std::move(shadow));
    }
    // Outside loadMutex: the parameter change notifies listeners (the editor), which may call back in.
    if (slot == Slot::model)
        switchToSplitOnFirstCapture();
    return {};
}

// ---- N11b: modes and Level lock ----------------------------------------------------------------------------------

void UmbrielProcessor::switchToSplitOnFirstCapture()
{
    if (captureEverLoaded.exchange(true))
        return;
    auto* mode = parameters.getParameter(umbriel::params::mode);
    if (mode != nullptr && juce::roundToInt(value(at(umbriel::params::mode))) == umbriel::params::modeDi)
        mode->setValueNotifyingHost(mode->convertTo0to1((float) umbriel::params::modeSplit));
}

void UmbrielProcessor::startLevelLock(const NamModel& installed, std::unique_ptr<NamModel> shadow)
{
    // The capture's normalisation gain as publish() gives the slot.
    captureNormalisationGain = installed.hasLoudness()
                                   ? juce::Decibels::decibelsToGain(targetLoudnessDb - (float) installed.getLoudness())
                                   : 1.0f;
    if (shadow == nullptr && installed.getFile().existsAsFile())
    {
        try
        {
            shadow = NamModel::load(installed.getFile());
        }
        catch (const std::exception&)
        {
            shadow.reset(); // Level lock stays at unity for this capture
        }
    }
    if (shadow != nullptr)
    {
        try
        {
            shadow->prepare(engine.getSpec().sampleRate, levelLockRenderBlock);
            // The shadow plays at the size the capture plays at (Quality).
            if (auto* slimmable = shadow->getSlimmable())
                slimmable->SetSlimmableSize(appliedQuality == qualityFull ? 1.0 : 0.0);
        }
        catch (const std::exception&)
        {
            shadow.reset();
        }
    }

    const std::lock_guard<std::mutex> lock(levelLockMutex);
    ++levelLockGeneration;
    levelLockShadow = std::move(shadow);
    levelLockDirty = false;
    levelLockHasSubmitted = false;
    if (levelLockShadow != nullptr)
    {
        // The gains playing now stay until this capture's arrive (a render later), so the level moves once, ramped,
        // instead of dropping to unity first and jumping again when the render lands.
        submitLevelLock(levelLockInputsNow());
    }
    else
    {
        // Nothing can render this capture: unity (Split, the reference, is 1 either way).
        levelLockWorker->cancel();
        engine.setLevelLockGains({});
    }
}

void UmbrielProcessor::resizeLevelLockShadow()
{
    std::shared_ptr<NamModel> shadow;
    {
        const std::lock_guard<std::mutex> lock(levelLockMutex);
        if (levelLockShadow == nullptr || levelLockShadow->getSlimmable() == nullptr)
            return;
        // A result rendered at the old size is dropped; the gains playing now stay until the new size's arrive (the
        // same capture at the other size is within about 1 dB, so nothing jumps meanwhile).
        ++levelLockGeneration;
        levelLockWorker->cancel();
        shadow = levelLockShadow;
    }
    // Outside levelLockMutex (a delivery in flight takes it). A cancelled render stops within one render block, and
    // under loadMutex nothing can submit another, so once idle the worker no longer touches the shadow.
    if (!levelLockWorker->waitUntilIdle(5000))
        return; // can't happen short of a hung worker; the gains stay as they are
    try
    {
        shadow->getSlimmable()->SetSlimmableSize(appliedQuality == qualityFull ? 1.0 : 0.0);
    }
    catch (const std::exception&)
    {
        return;
    }
    const std::lock_guard<std::mutex> lock(levelLockMutex);
    submitLevelLock(levelLockInputsNow());
}

void UmbrielProcessor::setLevelLockCab(const NamModel& installed, std::unique_ptr<NamModel> shadow)
{
    if (shadow == nullptr && installed.getFile().existsAsFile())
    {
        try
        {
            shadow = NamModel::load(installed.getFile());
        }
        catch (const std::exception&)
        {
            shadow.reset(); // Level lock renders without this cab
        }
    }
    if (shadow != nullptr)
    {
        try
        {
            shadow->prepare(engine.getSpec().sampleRate, levelLockRenderBlock);
        }
        catch (const std::exception&)
        {
            shadow.reset();
        }
    }
    // The timer sees the changed inputs (the cab is one of them) and recomputes.
    const std::lock_guard<std::mutex> lock(levelLockMutex);
    levelLockCab = std::move(shadow);
}

void UmbrielProcessor::resetLevelLock()
{
    const std::lock_guard<std::mutex> lock(levelLockMutex);
    ++levelLockGeneration;
    levelLockWorker->cancel();
    levelLockShadow.reset();
    levelLockDirty = levelLockHasSubmitted = false;
    engine.setLevelLockGains({});
}

engine::levellock::Inputs UmbrielProcessor::levelLockInputsNow() const
{
    const auto p = currentParameters();
    engine::levellock::Inputs inputs;
    inputs.split = p.split;
    inputs.inputGain = p.inputGain * p.calibrationGain;
    inputs.captureGain = p.normalize ? captureNormalisationGain : 1.0f;
    inputs.cabInPath = p.cabEnabled && ir != nullptr;
    inputs.cab = inputs.cabInPath ? levelLockCab : nullptr;
    // N13: each mode renders with the correction it plays with.
    {
        const std::lock_guard<std::mutex> alignLock(alignMutex);
        inputs.alignment = alignTable;
    }
    return inputs;
}

void UmbrielProcessor::submitLevelLock(const engine::levellock::Inputs& inputs)
{
    levelLockSubmitted = inputs;
    levelLockHasSubmitted = true;
    levelLockDirty = false;
    levelLockWorker->request(levelLockShadow, inputs, engine.getSpec().sampleRate, levelLockRenderBlock,
                             levelLockGeneration);
}

void UmbrielProcessor::updateLevelLock(bool immediate)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    const std::lock_guard<std::mutex> lock(levelLockMutex);
    if (levelLockShadow == nullptr)
        return;
    const auto now = levelLockInputsNow();
    if (levelLockHasSubmitted && now.sameTableAs(levelLockSubmitted))
    {
        levelLockDirty = false;
        return;
    }
    if (!immediate)
    {
        // Debounced: wait until the inputs have held still for levelLockDebounceMs (a drag recomputes once).
        const auto ms = juce::Time::getMillisecondCounter();
        if (!levelLockDirty || !now.sameTableAs(levelLockPending))
        {
            levelLockDirty = true;
            levelLockPending = now;
            levelLockDirtySince = ms;
            return;
        }
        if (ms - levelLockDirtySince < (juce::uint32) levelLockDebounceMs)
            return;
    }
    // The generation is kept: these gains are for the same capture, so a result still on its way may land first;
    // this newer request replaces it when it arrives.
    submitLevelLock(now);
}

bool UmbrielProcessor::waitForLevelLock(int timeoutMs)
{
    return levelLockWorker->waitUntilIdle(timeoutMs);
}

bool UmbrielProcessor::isLevelLockBusy()
{
    return levelLockWorker->isBusy();
}

// ---- end N11b -----------------------------------------------------------------------------------------------------

// ---- N13: auto-align ------------------------------------------------------------------------------------------------

// The calibration seam: the probe runs at the calibrated playing level from the active bass profile (N14b).
double UmbrielProcessor::alignmentProbeLevelDb() const
{
    // The calibrated playing level at the split input: the loudest note's peak after the calibration gain (-12 dBFS
    // by construction unless the gain hit its limit; the -12 assumption when uncalibrated). Read from an atomic, as
    // this runs under loadMutex and alignMutex and must not take calibrationMutex.
    return calibratedPeakDb.load();
}

bool UmbrielProcessor::sameAlignInputs(const AlignInputs& a, const AlignInputs& b)
{
    return a.driveDb == b.driveDb && a.gruntDb == b.gruntDb && a.attackDb == b.attackDb && a.cabKey == b.cabKey
           && a.cabInPath == b.cabInPath && a.cabWholeRig == b.cabWholeRig && a.probeLevelDb == b.probeLevelDb;
}

bool UmbrielProcessor::alignNeedsRefit(const AlignInputs& now, const AlignInputs& fitted)
{
    // 14 §5: the cab in the amp path (load, clear, on/off, placement), calibration, Drive / Grunt / Attack > 3 dB.
    const bool cabChanged = now.cabInPath != fitted.cabInPath
                            || (now.cabInPath
                                && (now.cabWholeRig != fitted.cabWholeRig
                                    || (!now.cabWholeRig && now.cabKey != fitted.cabKey)));
    return cabChanged || std::abs(now.driveDb - fitted.driveDb) > autoAlignRefitDb
           || std::abs(now.gruntDb - fitted.gruntDb) > autoAlignRefitDb
           || std::abs(now.attackDb - fitted.attackDb) > autoAlignRefitDb
           || std::abs(now.probeLevelDb - fitted.probeLevelDb) > 0.01;
}

UmbrielProcessor::AlignInputs UmbrielProcessor::alignInputsNow() const
{
    const auto p = currentParameters();
    AlignInputs inputs;
    inputs.driveDb = p.split.driveDb;
    inputs.gruntDb = p.split.gruntDb;
    inputs.attackDb = p.split.attackDb;
    inputs.cabKey = alignCabKey;
    inputs.cabInPath = p.cabEnabled && ir != nullptr;
    inputs.cabWholeRig = p.split.cabWholeRig;
    inputs.cabProbed = inputs.cabInPath && !inputs.cabWholeRig && alignCabSource.has_value();
    inputs.probeLevelDb = alignmentProbeLevelDb();
    return inputs;
}

void UmbrielProcessor::setAlignTableLocked(const engine::autoalign::Table& table, const juce::String& reason)
{
    alignTable = table;
    alignReason = reason;
    engine.setAlignTable(table);
}

void UmbrielProcessor::submitAutoAlign(const AlignInputs& inputs)
{
    ++alignGeneration;
    alignSubmitted = inputs;
    alignHasSubmitted = true;
    alignDirty = false;
    alignMeasuring = true;

    const auto p = currentParameters();
    engine::autoalign::Worker::Job job;
    job.generation = alignGeneration;
    job.capture = alignCaptureSource;
    job.capture.slimmableSize = appliedQuality == qualityFull ? 1.0 : 0.0;
    if (inputs.cabInPath && !inputs.cabWholeRig && alignCabSource.has_value())
        job.cab = *alignCabSource;
    auto& f = job.inputs;
    f.driveDb = p.split.driveDb;
    f.gruntDb = p.split.gruntDb;
    f.attackDb = p.split.attackDb;
    f.overlapOct = p.split.overlapOct;
    f.fizzAuto = p.split.fizzAuto;
    f.fizzHz = p.split.fizzHz;
    f.cabInPath = inputs.cabInPath;
    f.cabOnHighBand = inputs.cabInPath && !inputs.cabWholeRig;
    f.probeLevelDb = inputs.probeLevelDb;
    // The level match the fit weighs the bands with: Split's band balance at the current Blend, the band levels and the
    // capture's normalisation (Drive is compensated inside the path).
    const float t = (p.split.blend - 0.5f) / 0.5f;
    const float clean = p.split.cleanGain * engine::ModeMix::splitCut(t);
    const float amp = p.split.ampGain * engine::ModeMix::splitCut(-t) * (p.normalize ? alignCaptureGain : 1.0f);
    f.ampGain = clean > 0.0f && amp > 0.0f ? (double) (amp / clean) : 1.0;
    job.sampleRate = engine.getSpec().sampleRate;
    job.timeoutSeconds = alignTimeoutSeconds;
    job.fitTimeoutSeconds = alignFitTimeoutSeconds;
    alignWorker->request(std::move(job));
}

void UmbrielProcessor::startAutoAlign(const NamModel& installed, std::unique_ptr<NamModel> shadow)
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    ++alignGeneration;
    alignWorker->cancel();
    alignCaptureSource = {};
    alignCaptureSource.key = ++alignKeys;
    alignCaptureSource.file = installed.getFile();
    alignCaptureSource.provided = std::move(shadow);
    alignHasCapture = true;
    alignCanMeasure = alignCaptureSource.provided != nullptr || installed.getFile().existsAsFile();
    alignCaptureGain = installed.hasLoudness()
                           ? juce::Decibels::decibelsToGain(targetLoudnessDb - (float) installed.getLoudness())
                           : 1.0f;
    alignHasSubmitted = alignDirty = alignMeasuring = alignHasFitted = false;
    // The new capture plays at once, uncorrected; its fit crossfades in when it lands.
    setAlignTableLocked({}, {});
    if (alignRestoring)
        return; // finishAutoAlignRestore() plays the stored fit or measures
    if (!alignCanMeasure)
    {
        setAlignTableLocked(engine::autoalign::failedTable(),
                            "This capture can't be measured (no file to load a shadow from): playing without phase "
                            "correction");
        return;
    }
    submitAutoAlign(alignInputsNow());
}

void UmbrielProcessor::refitAutoAlignForQuality()
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    if (alignHasCapture && alignCanMeasure && !alignRestoring)
        submitAutoAlign(alignInputsNow()); // the correction playing stays until the new size's fit lands
}

void UmbrielProcessor::setAutoAlignCab(const NamModel* installed, std::unique_ptr<NamModel> shadow)
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    if (installed == nullptr)
    {
        alignCabKey = 0;
        alignCabSource.reset();
        return;
    }
    engine::autoalign::Worker::Source source;
    source.key = alignCabKey = ++alignKeys;
    source.file = installed->getFile();
    source.provided = std::move(shadow);
    if (source.provided != nullptr || source.file.existsAsFile())
        alignCabSource = std::move(source);
    else
        alignCabSource.reset(); // a cab with neither a file nor a shadow is left out of the probe
}

void UmbrielProcessor::resetAutoAlign()
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    ++alignGeneration;
    alignWorker->cancel();
    alignHasCapture = alignCanMeasure = alignMeasuring = alignHasSubmitted = alignDirty = alignHasFitted = false;
    alignCaptureSource = {};
    setAlignTableLocked({}, {});
}

void UmbrielProcessor::finishAutoAlignRestore(const juce::String& stored)
{
    namespace state = umbriel::state;
    // What actually loaded (read before the locks: getSlotReference() takes loadMutex itself).
    const auto capture = getSlotReference(Slot::model);
    const auto cab = getSlotReference(Slot::ir);
    std::lock_guard<std::mutex> guard(loadMutex);
    const std::lock_guard<std::mutex> lock(alignMutex);
    alignRestoring = false;
    if (!alignHasCapture)
        return;
    // 14 §5: a session reopens with its stored coefficients verbatim, without measuring, but only on the capture (and
    // high-band cab) they were fitted on, loaded as saved, and while the settings they depend on still hold. A
    // different file at the path, an older build's re-save or a missing cab measures instead.
    if (const auto fit = engine::autoalign::deserialiseStored(stored);
        fit.has_value() && capture.status == state::SlotStatus::loaded && capture.reference.sha256 == fit->captureSha)
    {
        AlignInputs fitted;
        fitted.driveDb = fit->driveDb;
        fitted.gruntDb = fit->gruntDb;
        fitted.attackDb = fit->attackDb;
        fitted.cabInPath = fit->cabInPath;
        fitted.cabWholeRig = fit->cabWholeRig;
        fitted.probeLevelDb = fit->probeLevelDb;
        fitted.cabKey = alignCabKey;
        fitted.cabProbed = fit->cabSha.isNotEmpty();
        const bool cabMatches = !fitted.cabProbed
                                || (cab.status == state::SlotStatus::loaded && cab.reference.sha256 == fit->cabSha
                                    && alignCabSource.has_value());
        if (cabMatches && !alignNeedsRefit(alignInputsNow(), fitted))
        {
            setAlignTableLocked(fit->table, "Restored with the session");
            alignSubmitted = alignFitted = fitted;
            alignHasSubmitted = alignHasFitted = true;
            alignMeasuring = alignDirty = false;
            return;
        }
    }
    if (alignCanMeasure)
        submitAutoAlign(alignInputsNow());
    else
        setAlignTableLocked(engine::autoalign::failedTable(),
                            "This capture can't be measured: playing without phase correction");
}

void UmbrielProcessor::updateAutoAlign(bool immediate)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    const std::lock_guard<std::mutex> lock(alignMutex);
    if (!alignHasCapture || !alignCanMeasure || alignRestoring)
        return;
    const auto now = alignInputsNow();
    if (alignHasSubmitted && !alignNeedsRefit(now, alignSubmitted))
    {
        alignDirty = false;
        return;
    }
    if (!immediate)
    {
        // Debounced: the inputs must hold still for autoAlignDebounceMs (a drag re-fits once).
        const auto ms = juce::Time::getMillisecondCounter();
        if (!alignDirty || !sameAlignInputs(now, alignPending))
        {
            alignDirty = true;
            alignPending = now;
            alignDirtySince = ms;
            return;
        }
        if (ms - alignDirtySince < (juce::uint32) autoAlignDebounceMs)
            return;
    }
    submitAutoAlign(now);
}

void UmbrielProcessor::setParameterValue(const char* id, float physical)
{
    if (auto* parameter = parameters.getParameter(id))
        parameter->setValueNotifyingHost(parameter->convertTo0to1(physical));
}

UmbrielProcessor::AlignAutoValues UmbrielProcessor::getAutoAlignValues()
{
    const auto p = currentParameters();
    const auto fitted = getAutoAlignment();
    const bool blend = p.split.mode == engine::Mode::blend;
    AlignAutoValues values;
    values.inverted = fitted.invertAmp;
    values.rotateDeg = (float) engine::autoalign::rotationDegrees(
        fitted, engine::autoalign::rotationHz(p.split.splitHz, blend), engine.getSpec().sampleRate);
    values.delayMs = (float) juce::jlimit(0.0, engine::autoalign::maxDelayMs, fitted.cleanDelayMs);
    return values;
}

void UmbrielProcessor::touchAlignControl(AlignControl control)
{
    namespace ids = umbriel::params;
    const auto seed = getAutoAlignValues();
    switch (control)
    {
        case AlignControl::polarity:
            if (juce::roundToInt(value(at(ids::alignPolarity))) == ids::alignPolarityAuto)
                setParameterValue(ids::alignPolarity,
                                  (float) (seed.inverted ? ids::alignPolarityInverted : ids::alignPolarityNormal));
            break;
        case AlignControl::rotate:
            if (flag(at(ids::alignRotateAuto)))
            {
                // The value first, then Manual: the audio thread never plays Manual with a stale value.
                setParameterValue(ids::alignRotate, seed.rotateDeg);
                setParameterValue(ids::alignRotateAuto, 0.0f);
            }
            break;
        case AlignControl::delay:
            if (flag(at(ids::alignDelayAuto)))
            {
                setParameterValue(ids::alignDelay, seed.delayMs);
                setParameterValue(ids::alignDelayAuto, 0.0f);
            }
            break;
    }
}

void UmbrielProcessor::alignAutoChanged(const juce::String& id, float newValue)
{
    namespace ids = umbriel::params;
    // Turned Manual on the message thread (the Auto toggle, a test, a preset): the parameter takes the auto value now, so
    // a value written after it plays, and the engine takes the flags as they are. On the audio thread (automation) the
    // engine latches the seed itself and syncAlignSeeds() writes it.
    if (newValue >= 0.5f || alignStateRestoring || !juce::MessageManager::existsAndIsCurrentThread())
        return;
    const bool rotate = id == ids::alignRotateAuto;
    if (rotate || id == ids::alignDelayAuto)
    {
        // A value that changed with the flag (a host or control surface writing Rotate, then Auto) differs from what the
        // audio thread last saw: it is explicit and plays as set.
        const char* valueId = rotate ? ids::alignRotate : ids::alignDelay;
        auto* parameter = parameters.getParameter(valueId);
        const float current = parameter->convertFrom0to1(parameter->getValue());
        if (std::abs(current - engine.getAlignParameterSeen(rotate))
            <= 0.5f * parameter->getNormalisableRange().interval)
        {
            const auto seed = getAutoAlignValues();
            setParameterIfChanged(valueId, rotate ? seed.rotateDeg : seed.delayMs);
        }
    }
    engine.resyncAlignManual();
}

bool UmbrielProcessor::setParameterIfChanged(const char* id, float physical)
{
    auto* parameter = parameters.getParameter(id);
    if (parameter == nullptr)
        return false;
    // Compared as the parameter would hold it (snapped to its step): an equal value is never re-sent to the host.
    const float target = parameter->convertFrom0to1(parameter->convertTo0to1(physical));
    const float current = parameter->convertFrom0to1(parameter->getValue());
    if (std::abs(target - current) <= 0.5f * parameter->getNormalisableRange().interval)
        return false;
    parameter->setValueNotifyingHost(parameter->convertTo0to1(physical));
    return true;
}

void UmbrielProcessor::syncAlignSeeds()
{
    namespace ids = umbriel::params;
    // A seed the engine latched when Rotate or Delay turned Manual goes into the parameter (then the parameter plays),
    // once: a parameter that already holds it (after snapping) isn't written again.
    const auto sync = [this](bool rotate, bool isAuto, const char* id)
    {
        const auto seed = engine.getAlignSeed(rotate);
        if (seed.pending && seed.generation == engine.getAlignManualGeneration() && !isAuto)
            setParameterIfChanged(id, seed.value);
    };
    sync(true, flag(at(ids::alignRotateAuto)), ids::alignRotate);
    sync(false, flag(at(ids::alignDelayAuto)), ids::alignDelay);
}

void UmbrielProcessor::realign()
{
    namespace ids = umbriel::params;
    setParameterValue(ids::alignPolarity, (float) ids::alignPolarityAuto);
    setParameterValue(ids::alignRotateAuto, 1.0f);
    setParameterValue(ids::alignDelayAuto, 1.0f);
    std::lock_guard<std::mutex> guard(loadMutex);
    const std::lock_guard<std::mutex> lock(alignMutex);
    if (alignHasCapture && alignCanMeasure && !alignRestoring)
        submitAutoAlign(alignInputsNow());
}

bool UmbrielProcessor::waitForAutoAlign(int timeoutMs)
{
    return alignWorker->waitUntilIdle(timeoutMs);
}

bool UmbrielProcessor::isAutoAlignBusy()
{
    return alignWorker->isBusy();
}

int UmbrielProcessor::getAlignProbeCount() const
{
    return alignWorker->getProbeCount();
}

void UmbrielProcessor::setAutoAlignTimeoutForTesting(double seconds)
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    alignTimeoutSeconds = seconds;
}

void UmbrielProcessor::setAutoAlignFitTimeoutForTesting(double seconds)
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    alignFitTimeoutSeconds = seconds;
}

engine::autoalign::Table UmbrielProcessor::getAlignTable()
{
    const std::lock_guard<std::mutex> lock(alignMutex);
    return alignTable;
}

engine::autoalign::Correction UmbrielProcessor::getAutoAlignment()
{
    const auto p = currentParameters();
    const std::lock_guard<std::mutex> lock(alignMutex);
    return engine::autoalign::select(alignTable, p.split.splitHz, p.split.lr4, p.split.mode == engine::Mode::blend)
        .correction;
}

UmbrielProcessor::AlignChipInfo UmbrielProcessor::getAlignChip()
{
    const auto p = currentParameters();
    const std::lock_guard<std::mutex> lock(alignMutex);
    if (!alignHasCapture)
        return { AlignChip::off, "Phase", "Phase alignment: load a capture" };
    if (p.split.align.any())
        return { AlignChip::manual, "Manual",
                 "A Phase control is manual. Re-align returns Polarity, Phase rotate and Fine delay to Auto" };
    if (alignMeasuring || !alignTable.valid)
        return { AlignChip::measuring, juce::String::fromUTF8("Measuring\xe2\x80\xa6"), "Locking phase..." };
    const bool blend = p.split.mode == engine::Mode::blend;
    const auto selection = engine::autoalign::select(alignTable, p.split.splitHz, p.split.lr4, blend);
    const auto where = blend ? juce::String("in Blend") : "at " + juce::String(juce::roundToInt(p.split.splitHz)) + " Hz";
    switch (selection.status)
    {
        case engine::autoalign::FitStatus::locked:
            return { AlignChip::locked, juce::String::fromUTF8("Locked \xe2\x9c\x93"), "Phase locked " + where };
        case engine::autoalign::FitStatus::ok:
            return { AlignChip::ok, "OK",
                     "Small dip (" + juce::String(selection.notchDb, 1) + " dB) " + where + ". Try X-ray to hear it" };
        case engine::autoalign::FitStatus::check:
            break;
    }
    auto detail = alignReason.isNotEmpty() && !alignTable.measured
                      ? alignReason
                      : juce::String("This capture shifts phase with level. Try Overlap -0.3, a higher Split, or Blend "
                                     "mode.");
    return { AlignChip::check, juce::String::fromUTF8("Check \xe2\x9a\xa0"), detail };
}

juce::String UmbrielProcessor::storedAutoAlign(const std::array<umbriel::state::SlotReference, umbriel::state::numSlots>& slots)
{
    namespace state = umbriel::state;
    const auto& capture = slots[(size_t) state::ampSlot];
    const auto& cab = slots[(size_t) state::cabSlot];
    const std::lock_guard<std::mutex> lock(alignMutex);
    // Only a fit that was measured for what plays now and isn't being replaced: a fit pending or running (Drive, a cab,
    // a Quality switch moved) or a failure is measured again on reopen. A capture that isn't loaded as its reference
    // says (a different file at the path) has no hash to tie the fit to.
    if (!alignHasCapture || !alignHasFitted || !alignTable.valid || !alignTable.measured || alignMeasuring || alignDirty
        || capture.status != state::SlotStatus::loaded || !state::ModelStore::isValidSha256(capture.reference.sha256))
        return {};
    engine::autoalign::StoredFit fit;
    fit.table = alignTable;
    fit.captureSha = capture.reference.sha256;
    if (alignFitted.cabProbed)
    {
        if (alignFitted.cabKey != alignCabKey || cab.status != state::SlotStatus::loaded
            || !state::ModelStore::isValidSha256(cab.reference.sha256))
            return {};
        fit.cabSha = cab.reference.sha256;
    }
    fit.driveDb = alignFitted.driveDb;
    fit.gruntDb = alignFitted.gruntDb;
    fit.attackDb = alignFitted.attackDb;
    fit.cabInPath = alignFitted.cabInPath;
    fit.cabWholeRig = alignFitted.cabWholeRig;
    fit.probeLevelDb = alignFitted.probeLevelDb;
    return engine::autoalign::serialise(fit);
}

// ---- end N13 ------------------------------------------------------------------------------------------------------

void UmbrielProcessor::clear(Slot slot)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    engine.reapRetired();
    publish(slot, nullptr);
}

void UmbrielProcessor::publish(Slot slot, std::unique_ptr<NamModel> newModel)
{
    publish(slot, std::move(newModel), nullptr);
}

void UmbrielProcessor::publish(Slot slot, std::unique_ptr<NamModel> newModel, const PendingReference* pending)
{
    if (slot == Slot::model && newModel == nullptr)
        resetLevelLock(); // N11b: no capture, nothing to lock to
    if (slot == Slot::ir && newModel == nullptr)
    {
        const std::lock_guard<std::mutex> lock(levelLockMutex);
        levelLockCab.reset(); // N11b: no cab for Level lock to render (the timer recomputes)
    }
    if (slot == Slot::model && newModel == nullptr)
        resetAutoAlign(); // N13: no capture, nothing to align
    if (slot == Slot::ir && newModel == nullptr)
        setAutoAlignCab(nullptr, nullptr); // N13: the timer re-fits if the cab was in the amp path

    // A fresh instance of the file already playing (a Quality switch) keeps the slot's reference if the file still
    // holds the same bytes; a load records its own (pending); anything else drops it.
    const auto* previous = slotRef(slot);
    const auto newFile = newModel != nullptr ? newModel->getFile() : juce::File();
    const bool sameFile = pending == nullptr && previous != nullptr && newFile != juce::File() && previous->getFile() == newFile;
    const auto newFileSha = sameFile ? umbriel::state::ModelStore::hashFile(newFile) : juce::String();

    // The audio thread crossfades to it at its next block; the outgoing instance comes back through the retire queue.
    auto instance = std::make_unique<engine::SlotInstance>();
    if (slot == Slot::model && newModel != nullptr && newModel->hasLoudness())
        instance->gain = juce::Decibels::decibelsToGain(targetLoudnessDb - (float) newModel->getLoudness());
    instance->model = std::move(newModel);

    slotRef(slot) = instance->model.get();
    const void* installed = slotRef(slot);
    engine.post(slot == Slot::model ? engine::Engine::SlotId::amp : engine::Engine::SlotId::cab, std::move(instance));
    updateLatency();
    // The session reference follows the slot, under loadMutex like the slot itself (getSlotReference() reads both
    // under it): a restored missing reference is dropped once the user loads or clears, and an overwritten file
    // reloaded by a Quality switch gets a reference derived from what now plays.
    if (pending != nullptr)
        slotReferences.remember(slotIndex(slot), pending->reference, installed, newFile, pending->installedSha256);
    else if (sameFile)
        slotReferences.carryOver(slotIndex(slot), previous, installed, newFile, newFileSha);
    else
        slotReferences.forget(slotIndex(slot));
}

// U4 readouts
float UmbrielProcessor::getEnvCutoffReadoutHz() const noexcept
{
    return engine.getMeters().envCutoffHz.load(std::memory_order_relaxed);
}

float UmbrielProcessor::getLowGlueReductionReadoutDb() const noexcept
{
    return engine.getMeters().lowGlueReductionDb.load(std::memory_order_relaxed);
}

float UmbrielProcessor::getCpuLoadReadout() const noexcept
{
    return (float) loadMeasurer.getLoadAsProportion();
}

float UmbrielProcessor::getLatencyReadoutMs() const noexcept
{
    const double rate = readoutHostRate.load(std::memory_order_relaxed);
    return rate > 0.0 ? (float) (1000.0 * getLatencySamples() / rate) : 0.0f;
}
// end U4 readouts

void UmbrielProcessor::updateLatency()
{
    // Constant for a given host rate, except while a model trained at another rate is loaded.
    setLatencySamples(engine.getLatencySamples(model, ir));
}

void UmbrielProcessor::applyQuality(NamModel& target)
{
    const int quality = (int) value(at(umbriel::params::quality));
    if (auto* slimmable = target.getSlimmable())
        slimmable->SetSlimmableSize(quality == qualityFull ? 1.0 : 0.0);
    appliedQuality = quality;
    qualityError.clear();
    failedQuality = -1;
}

void UmbrielProcessor::timerCallback()
{
    resetPoisonedModels();
    syncQualityToModel();
    analyseTuner();
    updateLevelLock();

    // N14b: follow the store when another instance changes the selection or the profile (about once a second), and
    // re-measure LN-low when Split has moved.
    if (++profilePollTicks >= 30)
    {
        profilePollTicks = 0;
        if (profileFilesStamp() != lastProfileStamp)
            reloadBassProfile();
    }
    updateCalibration();
    updateAutoAlign(); // N13
    syncAlignSeeds(); // N13
}

umbriel::analysis::TunerReading UmbrielProcessor::analyseTuner()
{
    // prepareToPlay (which re-prepares the tuner) holds the same lock, whichever thread the host calls it on.
    std::lock_guard<std::mutex> guard(loadMutex);
    tunerReading = engine.getTuner().analyse();
    return tunerReading;
}

int UmbrielProcessor::resetPoisonedModels()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    int handled = 0;
    for (const auto slot : { Slot::model, Slot::ir })
    {
        const auto id = slot == Slot::model ? engine::Engine::SlotId::amp : engine::Engine::SlotId::cab;
        auto& engineSlot = engine.getSlot(id);
        std::unique_ptr<engine::SlotInstance> instance(engineSlot.takePoisoned());
        if (instance == nullptr)
            continue;
        ++handled;

        // Superseded by a newer load (installed or still in the mailbox): just delete it. Only this thread posts,
        // under loadMutex, so an empty mailbox can't fill between this check and the post below.
        if (engineSlot.hasPending() || instance->model.get() != slotRef(slot))
            continue;

        try
        {
            // prepare() resets the model's state (and prewarms it); the audio thread no longer touches it.
            const auto& spec = engine.getSpec();
            instance->model->prepare(spec.sampleRate, spec.maxBlockSize);
        }
        catch (const std::exception&)
        {
            instance.reset();
            publish(slot, nullptr);
            continue;
        }
        engine.post(id, std::move(instance)); // crossfades in from the passthrough the slot plays meanwhile
    }
    return handled;
}

void UmbrielProcessor::syncQualityToModel()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    engine.reapRetired();

    const int quality = (int) value(at(umbriel::params::quality));
    if (model == nullptr || quality == appliedQuality)
    {
        // Nothing to switch (any earlier failure no longer applies).
        qualityError.clear();
        failedQuality = -1;
        return;
    }
    // Only A2 containers switch size (see NamModel::getSlimmable()); other models play their one size.
    if (model->getSlimmable() == nullptr)
    {
        appliedQuality = quality;
        return;
    }

    // The live instance is never touched: a fresh one is loaded from the file, built at the requested size and
    // crossfaded in. If that fails, appliedQuality keeps naming the size that plays and the error is reported;
    // the attempt is retried when the file changes or comes back, not reparsed on every tick.
    const auto file = model->getFile();
    const auto fileTime = file.existsAsFile() ? file.getLastModificationTime() : juce::Time();
    if (quality == failedQuality && fileTime == failedFileTime)
        return;

    juce::String error = "file not found";
    if (fileTime != juce::Time())
    {
        try
        {
            auto next = NamModel::load(file);
            const auto& spec = engine.getSpec();
            next->prepare(spec.sampleRate, spec.maxBlockSize);
            applyQuality(*next);
            publish(Slot::model, std::move(next));
            resizeLevelLockShadow(); // the shadow follows the new size; the gains stay until its own arrive
            refitAutoAlignForQuality(); // N13: the fit follows too; the correction playing stays until it lands
            return;
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
    }
    failedQuality = quality;
    failedFileTime = fileTime;
    qualityError = "Still playing " + juce::String(appliedQuality == qualityFull ? "Full" : "Lite") + ": couldn't reload "
                   + file.getFileName() + " (" + error + ")";
}

int UmbrielProcessor::getAppliedQuality()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return model != nullptr ? appliedQuality : -1;
}

juce::String UmbrielProcessor::getQualityError()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return qualityError;
}

juce::String UmbrielProcessor::getDescription(Slot slot)
{
    std::lock_guard<std::mutex> guard(loadMutex);
    const auto* target = slotRef(slot);
    if (target == nullptr)
        return {};
    // A store copy is named by its hash; show the name the player knows (N16).
    auto name = target->getFile().getFileName();
    if (const auto remembered = slotReferences.peek(slotIndex(slot));
        remembered.origin == umbriel::state::ModelOrigin::store && remembered.reference.fileHint.isNotEmpty())
        name = remembered.reference.fileHint;
    return name + "\n" + target->describe();
}

bool UmbrielProcessor::isModelSlimmable()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return model != nullptr && model->getSlimmable() != nullptr;
}

umbriel::state::SlotReference UmbrielProcessor::getSlotReference(Slot slot)
{
    // Under loadMutex throughout: a load publishes the model and records its reference under it in one step, so a
    // host saving on its own thread sees either the old model with its reference or the new one with its own,
    // never a new model without one (which would be derived from the file as "local").
    std::lock_guard<std::mutex> guard(loadMutex);
    const auto* target = slotRef(slot);
    return slotReferences.resolve(slotIndex(slot), target, target != nullptr ? target->getFile() : juce::File());
}

void UmbrielProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    using namespace umbriel;
    auto values = state::defaultParamValues();
    for (size_t i = 0; i < params::registry.size(); ++i)
        if (const auto* value = parameters.getRawParameterValue(params::registry[i].id))
            values[i] = value->load();

    const std::array<state::SlotReference, state::numSlots> slots { getSlotReference(Slot::model),
                                                                     getSlotReference(Slot::ir) };

    // Embedding (opt-in): the bytes of what plays, read from the store (verified) or the referenced file;
    // writeSession() embeds them only if they hash to the reference, the source is local and they fit the cap.
    state::EmbeddedModels embedding;
    embedding.enabled = embedModels.load();
    for (int index = 0; embedding.enabled && index < state::numSlots; ++index)
    {
        const auto& entry = slots[(size_t) index];
        if (entry.status != state::SlotStatus::loaded || entry.reference.source != state::sources::local)
            continue;
        // Defence in depth: whatever the reference says, a hash the store records as non-local is never embedded.
        if (const auto recorded = modelStore.info(entry.reference.sha256).source;
            recorded.isNotEmpty() && recorded != state::sources::local)
            continue;
        auto file = modelStore.find(entry.reference.sha256);
        if (file == juce::File() && juce::File::isAbsolutePath(entry.reference.path))
            file = juce::File(entry.reference.path);
        if (file.existsAsFile() && file.getSize() <= (juce::int64) embedding.capBytes)
            file.loadFileAsData(embedding.bytes[(size_t) index]);
    }
    const auto alignment = storedAutoAlign(slots); // N13
    auto tree = state::writeSession(values, slots, embedding, alignment);
    writeCurrentRig(tree); // N23
    state::writeBlob(tree, destData);
}

void UmbrielProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    using namespace umbriel;
    state::Session session;
    if (!state::readBlob(data, sizeInBytes, session))
        return; // corrupt, truncated or not ours: keep the current state

    // Rebuilt from the registry rather than taken from the blob, so every parameter gets a sane value.
    juce::ValueTree paramTree(parameters.state.getType());
    for (size_t i = 0; i < params::registry.size(); ++i)
    {
        juce::ValueTree param(state::paramType);
        param.setProperty("id", params::registry[i].id, nullptr);
        // Every parameter restores as saved, Tuner Mute included (like Mute): hosts and validators rely on exact recall.
        param.setProperty("value", session.params[i], nullptr);
        paramTree.appendChild(param, nullptr);
    }
    alignStateRestoring = true; // N13: restored Manual Phase values play as saved (no seeding)
    parameters.replaceState(paramTree);
    alignStateRestoring = false;
    engine.resyncAlignManual();
    // N33W: the session's envelope-filter values play as saved (a restore sets envSound without a gesture, so the Sound
    // macro doesn't fire), and the momentary monitoring states (Listen, Phone preview) go back to Off.
    setListenMode(ListenMode::off);
    setPhonePreview(false);

    setEmbedModelsInSession(session.embedModels);
    // N11b: a session that refers to a capture (even a missing one) keeps its mode when that capture loads; one
    // without a capture switches DI -> Split at its first load, as a fresh instance does.
    captureEverLoaded.store(!session.slots[(size_t) umbriel::state::ampSlot].isEmpty());
    // N13: while the slots load, a capture isn't measured; finishAutoAlignRestore() plays the stored fit or measures.
    {
        const std::lock_guard<std::mutex> lock(alignMutex);
        alignRestoring = true;
    }
    for (const auto slot : { Slot::model, Slot::ir })
    {
        const auto index = (size_t) slotIndex(slot);
        const auto& reference = session.slots[index];
        // Embedded bytes (already checked against the reference's hash) go into the store, where the resolution
        // below finds them if the path doesn't hold the file.
        if (!session.embedded[index].isEmpty())
            modelStore.importBytes(session.embedded[index], session.embeddedExtension[index], reference.fileHint,
                                   state::sources::local, reference.sha256);
        loadReference(slot, reference);
    }
    finishAutoAlignRestore(session.alignment); // N13
    restoreCurrentRig(data, sizeInBytes);      // N23
}

// ---- N16 ----------------------------------------------------------------------------------------------------------

umbriel::state::SlotStatus UmbrielProcessor::loadReference(Slot slot, const umbriel::state::ModelReference& saved)
{
    namespace state = umbriel::state;
    using state::SlotStatus;
    using state::ModelOrigin;
    state::SlotReference result { saved, SlotStatus::empty, ModelOrigin::none, {} };

    if (!saved.isEmpty())
    {
        const bool hashKnown = state::ModelStore::isValidSha256(saved.sha256); // schema 0 saved no hash
        const juce::File atPath = juce::File::isAbsolutePath(saved.path) ? juce::File(saved.path) : juce::File();
        const bool pathExists = atPath != juce::File() && atPath.existsAsFile();
        const auto pathHash = pathExists ? state::ModelStore::hashFile(atPath) : juce::String();

        juce::File chosen;
        if (pathExists && (!hashKnown || pathHash == saved.sha256))
        {
            chosen = atPath;
            result.status = SlotStatus::loaded;
            result.origin = ModelOrigin::path;
            if (!hashKnown && pathHash.isNotEmpty())
                result.reference.sha256 = pathHash;
        }
        else if (const auto stored = hashKnown ? modelStore.find(saved.sha256) : juce::File(); stored != juce::File())
        {
            chosen = stored; // the path is missing or holds a different file: the original's bytes win
            result.status = SlotStatus::loaded;
            result.origin = ModelOrigin::store;
        }
        else if (pathExists)
        {
            chosen = atPath; // a different file at the path and no copy of the original: play it, flagged
            result.status = SlotStatus::changed;
            result.origin = ModelOrigin::path;
        }
        else
        {
            result.status = SlotStatus::missing;
        }

        // A hash the store knows by another source (TONE3000) stays that, whatever the session says: never embedded.
        if (const auto recorded = modelStore.info(result.reference.sha256).source;
            recorded.isNotEmpty() && recorded != state::sources::local)
            result.reference.source = recorded;

        if (chosen != juce::File())
        {
            // Installed together with its reference (see PendingReference).
            const PendingReference pending { result, result.origin == ModelOrigin::store ? saved.sha256 : pathHash };
            if (const auto error = installFile(slot, chosen, &pending); error.isNotEmpty())
            {
                const auto name = saved.fileHint.isNotEmpty() ? saved.fileHint : state::fileNameOfSavedPath(saved.path);
                result.status = SlotStatus::failed;
                result.origin = ModelOrigin::none;
                result.error = error.replace(chosen.getFileName(), name);
            }
            else
            {
                // Keeps the store complete for sessions saved before it existed or on another machine.
                if (result.status == SlotStatus::loaded && result.origin == ModelOrigin::path)
                    modelStore.importFile(atPath, result.reference.source);
                return result.status;
            }
        }
    }

    // A reference that didn't load leaves the slot empty rather than playing the previous session's model; the chain
    // keeps playing without it. Its reference is kept (and saved again unchanged), recorded as the slot empties.
    {
        std::lock_guard<std::mutex> guard(loadMutex);
        engine.reapRetired();
        const PendingReference pending { result, {} };
        publish(slot, nullptr, &pending);
    }
    return result.status;
}

umbriel::state::SlotStatus UmbrielProcessor::reconnect(Slot slot)
{
    return loadReference(slot, getSlotReference(slot).reference);
}

UmbrielProcessor::RelinkResult UmbrielProcessor::relink(Slot slot, const juce::File& file)
{
    namespace state = umbriel::state;
    const auto before = getSlotReference(slot).reference;
    const auto chosenHash = state::ModelStore::hashFile(file);
    const bool matches = state::ModelStore::isValidSha256(before.sha256) && chosenHash == before.sha256;

    // The same bytes as a TONE3000 reference are still a TONE3000 model.
    const bool tone3000 = matches && before.source == state::sources::tone3000;
    RelinkResult result;
    // N22: and keeps its toneId/modelId, so the session can still restore it from TONE3000 elsewhere.
    result.error = tone3000 ? loadFileWithIds(slot, file, state::sources::tone3000, before.toneId, before.modelId)
                            : loadFile(slot, file, state::sources::local);
    result.matchedReference = result.error.isEmpty() && matches;
    return result;
}

UmbrielProcessor::SlotStatusInfo UmbrielProcessor::getSlotStatus(Slot slot)
{
    namespace state = umbriel::state;
    const auto current = getSlotReference(slot);
    SlotStatusInfo info;
    info.status = current.status;
    info.origin = current.origin;
    info.sha256 = current.reference.sha256;
    info.originalPath = current.reference.path;
    info.source = current.reference.source;
    info.error = current.error;
    info.displayName = current.reference.fileHint.isNotEmpty() ? current.reference.fileHint
                                                               : state::fileNameOfSavedPath(current.reference.path);
    if (info.displayName.isEmpty() && state::ModelStore::isValidSha256(info.sha256))
        info.displayName = modelStore.info(info.sha256).originalName;
    return info;
}

// ---- N14b: bass profiles and calibration ----------------------------------------------------------------------

void UmbrielProcessor::applyCalibrationLevels(const ActiveCalibration& c)
{
    // Uncalibrated stays exactly the engine defaults (unity, -12, -18, -12), so the output is bit-identical.
    calibrationGainLinear.store(c.calibrated ? juce::Decibels::decibelsToGain((float) c.gainDb) : 1.0f);
    for (size_t i = 0; i < calibratedLoudestDb.size(); ++i)
    {
        calibratedLoudestDb[i].store(c.calibrated ? (float) c.loudestNoteDb[i] : -12.0f);
        calibratedTypicalDb[i].store(c.calibrated ? (float) c.typicalDb[i] : -18.0f);
    }
    calibratedLowDb.store(c.calibrated ? (float) c.loudestNoteLowDb : -12.0f);
    calibratedPeakDb.store(c.calibrated ? c.loudestPeakDb : umbriel::analysis::CalibrationResult::referencePeakDb);
    ++calibrationChanges;
}

void UmbrielProcessor::applyBassProfile(const umbriel::state::BassProfile& profile)
{
    using umbriel::analysis::calibrationStyles;
    ActiveCalibration c;
    c.profileId = profile.id;
    c.profileName = profile.id.isNotEmpty() ? profile.name : juce::String();
    std::vector<float> snippet;
    if (profile.calibrated)
    {
        c.calibrated = true;
        c.gainDb = profile.gainDb;
        c.loudestPeakDb = profile.peakDb + profile.gainDb;
        for (size_t i = 0; i < calibrationStyles.size(); ++i)
        {
            c.loudestNoteDb[i] = profile.calibratedLoudestNoteDb(calibrationStyles[i]);
            c.typicalDb[i] = profile.calibratedTypicalDb(calibrationStyles[i]);
        }
        c.loudestNoteLowDb = profile.calibratedLoudestNoteLowDb();
        c.lowPassHz = profile.lowPassHz;
        double rate = 0.0;
        if (!profileStore.loadSnippet(profile, snippet, rate) || std::abs(rate - calibrationSampleRate) > 0.5)
            snippet.clear(); // no re-measure without a snippet at the engine rate; LN-low stays as stored
    }
    // N33W: the envelope filter's E_LN (16 §4): the snippet, at the level the detector hears it (after the calibration
    // gain), replayed through the filter's own follower, once per Detector low cut grid point (the engine adds Comp's
    // gain per block). Without a snippet, the calibrated peak stands in for every entry.
    umbriel::dsp::envf::CalibrationTable envCalibration;
    if (c.calibrated)
    {
        if (!snippet.empty())
        {
            std::vector<float> heard(snippet);
            const float gain = juce::Decibels::decibelsToGain((float) c.gainDb);
            for (auto& s : heard)
                s *= gain;
            envCalibration = umbriel::dsp::envf::EnvelopeFilter::measureCalibrationTable(heard.data(), (int) heard.size(),
                                                                                        calibrationSampleRate);
        }
        else
        {
            envCalibration = umbriel::dsp::envf::CalibrationTable::uniform(c.loudestPeakDb);
        }
    }
    setEnvelopeCalibration(envCalibration);
    {
        const std::lock_guard<std::mutex> lock(calibrationMutex);
        activeCalibration = c;
        activeSnippet = std::move(snippet);
        ++profileGeneration; // a re-measure still running for the previous profile is dropped
        lowLastSplitHz = 0.0f; // re-check Split against where this profile measured LN-low
    }
    applyCalibrationLevels(c);
}

void UmbrielProcessor::reloadBassProfile()
{
    lastProfileStamp = profileFilesStamp();
    applyBassProfile(profileStore.getSelected());
}

juce::String UmbrielProcessor::profileFilesStamp() const
{
    // The selection file and the selected profile's file: their sizes and modification times.
    const auto stamp = [](const juce::File& f)
    {
        return f.existsAsFile() ? juce::String(f.getSize()) + "@" + juce::String(f.getLastModificationTime().toMilliseconds())
                                : juce::String("-");
    };
    const auto id = profileStore.getSelectedId();
    return stamp(profileStore.getSelectionFile()) + "|" + id + "|"
           + (id.isNotEmpty() ? stamp(profileStore.fileFor(id)) : juce::String("-"));
}

UmbrielProcessor::ActiveCalibration UmbrielProcessor::getActiveCalibration() const
{
    const std::lock_guard<std::mutex> lock(calibrationMutex);
    return activeCalibration;
}

juce::Array<umbriel::state::BassProfile> UmbrielProcessor::listProfiles()
{
    return profileStore.list();
}

juce::Result UmbrielProcessor::selectProfile(const juce::String& id)
{
    const auto result = id.isEmpty() ? profileStore.clearSelection() : profileStore.select(id);
    reloadBassProfile();
    return result;
}

juce::Result UmbrielProcessor::renameProfile(const juce::String& id, const juce::String& newName)
{
    const auto result = profileStore.rename(id, newName);
    reloadBassProfile();
    return result;
}

juce::Result UmbrielProcessor::deleteProfile(const juce::String& id)
{
    const auto result = profileStore.remove(id);
    reloadBassProfile();
    return result;
}

juce::Result UmbrielProcessor::saveCalibratedProfile(const juce::String& name, umbriel::state::Pickups pickups,
                                                     const umbriel::analysis::CalibrationResult& result,
                                                     const std::vector<float>& loudestNote, juce::String* newId)
{
    if (!result.isUsable())
        return juce::Result::fail("This calibration can't be used: " + result.statusText());
    auto profile = profileStore.create(name.trim().isNotEmpty() ? name : juce::String("My bass"), pickups);
    if (profile.id.isEmpty())
        return juce::Result::fail("Couldn't create the profile in " + profileStore.getDirectory().getFullPathName());
    profile.applyCalibration(result);
    juce::Result saved = profileStore.saveSnippet(profile, loudestNote, calibrationSampleRate);
    if (saved.wasOk())
        saved = profileStore.save(profile);
    if (saved.wasOk())
        saved = profileStore.select(profile.id);
    if (saved.failed())
    {
        profileStore.remove(profile.id);
        reloadBassProfile();
        return saved;
    }
    reloadBassProfile();
    if (newId != nullptr)
        *newId = profile.id;
    return juce::Result::ok();
}

void UmbrielProcessor::startCalibrationRecording(double seconds)
{
    std::lock_guard<std::mutex> guard(loadMutex); // prepareToPlay re-prepares the recorder under the same lock
    engine.getCalibrationRecorder().start(seconds);
}

UmbrielProcessor::CalibrationRecording UmbrielProcessor::drainCalibrationRecording()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    auto& recorder = engine.getCalibrationRecorder();
    CalibrationRecording r;
    r.complete = recorder.drain();
    r.progress = recorder.getProgress();
    r.peakDb = juce::jmax(engine::Engine::meterFloorDb, juce::Decibels::gainToDecibels(recorder.takeDrainedPeak(), -200.0f));
    r.droppedSamples = recorder.getDroppedSamples();
    return r;
}

std::vector<float> UmbrielProcessor::getCalibrationTake()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    return engine.getCalibrationRecorder().getTake();
}

void UmbrielProcessor::stopCalibrationRecording()
{
    std::lock_guard<std::mutex> guard(loadMutex);
    engine.getCalibrationRecorder().stop();
}

umbriel::analysis::CalibrationAnalyser::Options UmbrielProcessor::calibrationAnalysisOptions() const
{
    umbriel::analysis::CalibrationAnalyser::Options o;
    o.sampleRate = calibrationSampleRate;
    o.lowPassHz = value(at(umbriel::params::splitFreq));
    o.lowGuardOn = flag(at(umbriel::params::compLowGuard));
    o.lowGuardHz = value(at(umbriel::params::compLowGuardHz));
    return o;
}

void UmbrielProcessor::updateCalibration(bool immediate)
{
    using umbriel::analysis::CalibrationAnalyser;
    // A finished re-measure: apply it unless the profile changed meanwhile.
    if (lowJob.valid())
    {
        if (lowJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        const double lowDb = lowJob.get();
        ActiveCalibration c;
        {
            const std::lock_guard<std::mutex> lock(calibrationMutex);
            if (lowJobGeneration != profileGeneration || !activeCalibration.calibrated || !std::isfinite(lowDb))
                return;
            activeCalibration.loudestNoteLowDb = lowDb + activeCalibration.gainDb;
            activeCalibration.lowPassHz = lowJobHz;
            c = activeCalibration;
        }
        ++lowRecomputes;
        applyCalibrationLevels(c);
        return;
    }

    const float splitHz = value(at(umbriel::params::splitFreq));
    const auto now = juce::Time::getMillisecondCounter();
    const std::lock_guard<std::mutex> lock(calibrationMutex);
    if (!activeCalibration.calibrated || activeSnippet.empty())
        return;
    if (splitHz != lowLastSplitHz)
    {
        lowLastSplitHz = splitHz;
        lowSplitChangedAt = now;
        if (!immediate)
            return;
    }
    if (!immediate && now - lowSplitChangedAt < (juce::uint32) lowRecomputeDebounceMs)
        return;
    if (!CalibrationAnalyser::needsLowRecompute(activeCalibration.lowPassHz, splitHz))
        return;

    lowJobGeneration = profileGeneration;
    lowJobHz = juce::jlimit(umbriel::dsp::LinkwitzRileyCrossover::minSplitHz,
                            umbriel::dsp::LinkwitzRileyCrossover::maxSplitHz, (double) splitHz);
    lowJob = std::async(std::launch::async,
                        [snippet = activeSnippet, hz = lowJobHz]
                        {
                            umbriel::analysis::CalibrationResult r;
                            CalibrationAnalyser::recomputeLow(r, snippet, hz, calibrationSampleRate);
                            return r.loudestNoteLowDb;
                        });
}

bool UmbrielProcessor::waitForCalibrationIdle(int timeoutMs)
{
    if (lowJob.valid() && lowJob.wait_for(std::chrono::milliseconds(timeoutMs)) != std::future_status::ready)
        return false;
    if (lowJob.valid())
        updateCalibration();
    return !lowJob.valid();
}

// ---- N33W: envelope filter, Translate, phone preview, listen modes, sonar tap ---------------------------------------

void UmbrielProcessor::setListenMode(ListenMode mode)
{
    static_assert((int) ListenMode::soloClean == (int) engine::Listen::soloClean
                  && (int) ListenMode::soloAmp == (int) engine::Listen::soloAmp
                  && (int) ListenMode::xray == (int) engine::Listen::xray);
    engine.setListen(static_cast<engine::Listen>(juce::jlimit(0, 3, (int) mode)));
}

UmbrielProcessor::ListenMode UmbrielProcessor::getListenMode() const
{
    return static_cast<ListenMode>(engine.getListen());
}

int UmbrielProcessor::readSonar(float* dest, int maxSamples)
{
    return engine.readSonar(dest, maxSamples);
}

void UmbrielProcessor::setPhonePreview(bool on)
{
    engine.setPhonePreview(on);
}

bool UmbrielProcessor::getPhonePreview() const
{
    return engine.getPhonePreview();
}

float UmbrielProcessor::getPhoneAudibility() const
{
    return engine.getPhoneAudibility();
}

// Layout: off (smooth, fast, audio), then smooth and fast per low cut grid point. Each value is its own atomic, so a
// reader mid-update (a profile switch) sees a mix of two profiles' entries for one block at worst.
void UmbrielProcessor::setEnvelopeCalibration(const umbriel::dsp::envf::CalibrationTable& table)
{
    constexpr size_t n = (size_t) umbriel::dsp::envf::CalibrationTable::numLowCuts;
    envCalibration[0].store((float) table.off.smoothDb);
    envCalibration[1].store((float) table.off.fastDb);
    envCalibration[2].store((float) table.off.audioDb);
    for (size_t k = 0; k < n; ++k)
    {
        envCalibration[3 + k].store((float) table.smoothDb[k]);
        envCalibration[3 + n + k].store((float) table.fastDb[k]);
    }
}

umbriel::dsp::envf::CalibrationTable UmbrielProcessor::getEnvelopeCalibration() const
{
    constexpr size_t n = (size_t) umbriel::dsp::envf::CalibrationTable::numLowCuts;
    umbriel::dsp::envf::CalibrationTable t;
    t.off.smoothDb = envCalibration[0].load(std::memory_order_relaxed);
    t.off.fastDb = envCalibration[1].load(std::memory_order_relaxed);
    t.off.audioDb = envCalibration[2].load(std::memory_order_relaxed);
    for (size_t k = 0; k < n; ++k)
    {
        t.smoothDb[k] = envCalibration[3 + k].load(std::memory_order_relaxed);
        t.fastDb[k] = envCalibration[3 + n + k].load(std::memory_order_relaxed);
    }
    return t;
}

void UmbrielProcessor::applyEnvelopeSound(int sound)
{
    namespace ids = umbriel::params;
    using namespace umbriel::dsp::envf;
    sound = juce::jlimit(0, 3, sound);
    // Each write is its own complete gesture, as a player's edit would be (the host records it as one in touch/latch).
    const auto write = [this](const char* id, float physical)
    {
        auto* parameter = parameters.getParameter(id);
        const float target = parameter->convertFrom0to1(parameter->convertTo0to1(physical));
        if (std::abs(target - parameter->convertFrom0to1(parameter->getValue()))
            <= 0.5f * parameter->getNormalisableRange().interval)
            return;
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->convertTo0to1(physical));
        parameter->endChangeGesture();
    };
    write(ids::envSound, (float) sound);
    const auto s = soundDefaults(static_cast<Sound>(sound));
    write(ids::envVoice, s.voicing == Voicing::bandPass ? 1.0f : 0.0f);
    write(ids::envPoles, s.slope == Slope::bright ? 1.0f : 0.0f);
    write(ids::envResponse, (float) static_cast<int>(s.response));
    write(ids::envCutoff, (float) s.cutoffHz);
    write(ids::envSweep, (float) s.sweepOct);
    write(ids::envResonance, (float) s.resonance);
    write(ids::envMix, (float) (100.0 * s.mix));
    write(ids::envSaturation, (float) (100.0 * s.saturation));
}

// The end of a gesture on envSound is a player's pick in an editor: host automation and session restores set the value
// without gestures, so they never fire the macro (and renders don't depend on when a timer runs).
void UmbrielProcessor::EnvSoundGestureListener::parameterGestureChanged(int, bool gestureIsStarting)
{
    if (gestureIsStarting || applying)
        return;
    const juce::ScopedValueSetter<bool> guard(applying, true);
    owner.applyEnvelopeSound(juce::roundToInt(owner.value(at(umbriel::params::envSound))));
}

// ---- N22: TONE3000 in the capture slot ----------------------------------------------------------------------------

juce::String UmbrielProcessor::loadTone3000(Slot slot, const juce::File& storeFile, const umbriel::net::Tone& tone,
                                            const umbriel::net::Model& downloaded)
{
    namespace state = umbriel::state;
    const auto sha = state::ModelStore::hashFile(storeFile);
    if (!state::ModelStore::isValidSha256(sha))
        return "The downloaded model can't be read.";

    state::ModelReference reference { storeFile.getFullPathName(), sha,
                                      downloaded.name.isNotEmpty() ? downloaded.name : storeFile.getFileName() };
    reference.source = state::sources::tone3000;
    reference.toneId = tone.id != 0 ? tone.id : downloaded.toneId;
    reference.modelId = downloaded.id;

    // Recorded in this instance's store as tone3000 before it plays (the service's store is the same folder in
    // production; tests give each processor its own), so no save, however timed, can embed it.
    modelStore.importFile(storeFile, state::sources::tone3000);
    const PendingReference pending { { reference, state::SlotStatus::loaded, state::ModelOrigin::path, {} }, sha };
    if (const auto error = installFile(slot, storeFile, &pending); error.isNotEmpty())
        return error;

    Tone3000Info info;
    info.toneId = reference.toneId;
    info.modelId = reference.modelId;
    info.modelName = reference.fileHint;
    {
        const std::lock_guard<std::mutex> lock(tone3000Mutex);
        tone3000Details[(size_t) slotIndex(slot)] = info;
    }
    if (tone.id != 0)
        setTone3000Details(slot, tone);
    return {};
}

UmbrielProcessor::Tone3000Info UmbrielProcessor::getTone3000Info(Slot slot)
{
    const auto reference = getSlotReference(slot).reference;
    Tone3000Info info;
    if (reference.source != umbriel::state::sources::tone3000 || reference.toneId == 0)
        return info;
    {
        const std::lock_guard<std::mutex> lock(tone3000Mutex);
        const auto& known = tone3000Details[(size_t) slotIndex(slot)];
        if (known.toneId == reference.toneId)
            info = known;
    }
    info.toneId = reference.toneId;
    info.modelId = reference.modelId;
    if (info.modelName.isEmpty())
        info.modelName = reference.fileHint;
    return info;
}

juce::StringArray UmbrielProcessor::modelHashesInUse()
{
    juce::StringArray hashes;
    for (const auto slot : { Slot::model, Slot::ir })
        if (const auto sha = getSlotReference(slot).reference.sha256; sha.isNotEmpty())
            hashes.add(sha);
    return hashes;
}

void UmbrielProcessor::setTone3000Details(Slot slot, const umbriel::net::Tone& tone)
{
    const std::lock_guard<std::mutex> lock(tone3000Mutex);
    auto& info = tone3000Details[(size_t) slotIndex(slot)];
    if (info.toneId != tone.id)
        info = {};
    info.toneId = tone.id;
    info.title = tone.title;
    info.creator = tone.creator.name();
    info.gear = tone.gear;
    info.format = tone.format;
    info.license = tone.license;
    info.url = tone.url;
    info.hasDetails = true;
}
// ---- N23: rigs ------------------------------------------------------------------------------------------------------

umbriel::state::ModelReference UmbrielProcessor::toModelReference(const umbriel::state::RigSlot& slot)
{
    namespace state = umbriel::state;
    if (!slot.refersToModel())
        return {};
    // A rig's reference has a hash and no path: loadReference() finds it in the store.
    state::ModelReference reference;
    reference.sha256 = slot.sha256;
    reference.fileHint = slot.fileHint;
    reference.source = slot.source == state::rigSources::tone3000 ? juce::String(state::sources::tone3000)
                                                                  : juce::String(state::sources::local);
    reference.toneId = slot.toneId; // a TONE3000 model missing from the store can be downloaded again (N22)
    reference.modelId = slot.modelId;
    return reference;
}

umbriel::state::RigSlot UmbrielProcessor::toRigSlot(const umbriel::state::SlotReference& slot)
{
    namespace state = umbriel::state;
    state::RigSlot result;
    const auto& reference = slot.reference;
    if (reference.isEmpty() || !state::ModelStore::isValidSha256(reference.sha256))
        return result; // nothing, or a pre-hash reference a rig can't find again
    result.source = reference.source == state::sources::tone3000 ? state::rigSources::tone3000 : state::rigSources::file;
    result.sha256 = reference.sha256;
    result.fileHint = reference.fileHint.isNotEmpty() ? reference.fileHint : state::fileNameOfSavedPath(reference.path);
    result.title = result.fileHint.upToLastOccurrenceOf(".", false, false);
    if (result.title.isEmpty())
        result.title = result.fileHint;
    result.toneId = reference.toneId;
    result.modelId = reference.modelId;
    return result;
}

UmbrielProcessor::RigApplyResult UmbrielProcessor::applyRig(const umbriel::state::Rig& rig)
{
    namespace state = umbriel::state;
    namespace ids = umbriel::params;
    RigApplyResult result;

    // Parameters first, so a capture the rig loads is measured (auto-align) and levelled (Level lock) at the rig's
    // settings. Values, not gestures: Sound macros and Comp Style defaults don't fire, Manual Phase values play as
    // stored (no seeding), as in a restore.
    alignStateRestoring = true;
    for (size_t i = 0; i < ids::registry.size(); ++i)
        if (state::isRigParameter(i))
            setParameterIfChanged(ids::registry[i].id, rig.params[i]);
    alignStateRestoring = false;
    engine.resyncAlignManual();

    // The rig's Mode stands: a capture it loads doesn't count as a first capture (no DI -> Split).
    if (rig.slots[(size_t) state::ampSlot].refersToModel())
        captureEverLoaded.store(true);

    for (const auto slot : { Slot::model, Slot::ir })
    {
        const auto index = (size_t) slotIndex(slot);
        const auto& wanted = rig.slots[index];
        const auto current = getSlotReference(slot);
        if (!wanted.refersToModel())
        {
            if (!current.reference.isEmpty() || slotRef(slot) != nullptr)
                clear(slot);
            result.slots[index] = state::SlotStatus::empty;
            continue;
        }
        // Already playing this file: kept, with its fit and Level lock gains.
        if (current.status == state::SlotStatus::loaded && current.reference.sha256 == wanted.sha256)
        {
            result.slots[index] = state::SlotStatus::loaded;
            continue;
        }
        result.slots[index] = loadReference(slot, toModelReference(wanted));
        if (result.slots[index] != state::SlotStatus::loaded)
        {
            const auto name = wanted.title.isNotEmpty() ? wanted.title : wanted.fileHint;
            const auto what = slot == Slot::model ? juce::String("Capture") : juce::String("Cab IR");
            result.error << (result.error.isEmpty() ? "" : "\n") << what << " \"" << name << "\" "
                         << (result.slots[index] == state::SlotStatus::missing ? "isn't on this computer"
                                                                               : "didn't load")
                         << ": use Locate... in its slot.";
        }
    }
    return result;
}

umbriel::state::Rig UmbrielProcessor::captureRig(const juce::String& name) const
{
    namespace state = umbriel::state;
    namespace ids = umbriel::params;
    state::Rig rig;
    rig.name = name;
    for (size_t i = 0; i < ids::registry.size(); ++i)
        rig.params[i] = state::isRigParameter(i) ? value(i) : ids::registry[i].defaultValue;
    // getSlotReference() takes loadMutex (it doesn't change what the slot holds).
    auto& self = const_cast<UmbrielProcessor&>(*this);
    rig.slots[(size_t) state::ampSlot] = toRigSlot(self.getSlotReference(Slot::model));
    rig.slots[(size_t) state::cabSlot] = toRigSlot(self.getSlotReference(Slot::ir));
    return rig;
}

juce::String UmbrielProcessor::loadRigById(const juce::String& id)
{
    umbriel::state::RigLibraryEntry entry;
    if (!rigLibrary.find(id, entry))
        return "This rig can't be found";
    const auto result = applyRig(entry.rig);
    setCurrentRig(entry.id, entry.rig);
    return result.error;
}

void UmbrielProcessor::setCurrentRig(const juce::String& id, const umbriel::state::Rig& rig)
{
    const std::lock_guard<std::mutex> lock(rigMutex);
    currentRigId = id;
    currentRigName = rig.name;
    currentRigSnapshot = rig;
    currentRigHasSnapshot = true;
}

void UmbrielProcessor::clearCurrentRig()
{
    const std::lock_guard<std::mutex> lock(rigMutex);
    currentRigId.clear();
    currentRigName.clear();
    currentRigSnapshot = {};
    currentRigHasSnapshot = false;
}

juce::String UmbrielProcessor::getCurrentRigId() const
{
    const std::lock_guard<std::mutex> lock(rigMutex);
    return currentRigId;
}

juce::String UmbrielProcessor::getCurrentRigName() const
{
    const std::lock_guard<std::mutex> lock(rigMutex);
    return currentRigName;
}

bool UmbrielProcessor::isRigModified()
{
    namespace state = umbriel::state;
    namespace ids = umbriel::params;
    const std::lock_guard<std::mutex> lock(rigMutex);
    if (currentRigId.isEmpty())
        return false;
    if (!currentRigHasSnapshot)
        return true; // a session's rig that is no longer in the library: can't tell, so say so
    for (size_t i = 0; i < ids::registry.size(); ++i)
    {
        if (!state::isRigParameter(i))
            continue;
        const auto& spec = ids::registry[i];
        // The parameter holds the rig's value snapped to its step (and through its skew).
        const float tolerance = 0.5f * spec.step + 1.0e-4f * (spec.maxValue - spec.minValue);
        if (std::abs(value(i) - currentRigSnapshot.params[i]) > tolerance)
            return true;
    }
    for (int slot = 0; slot < state::numSlots; ++slot)
    {
        const auto& wanted = currentRigSnapshot.slots[(size_t) slot];
        const auto now = slotReferences.peek(slot).reference; // no hashing: the remembered reference
        if (wanted.refersToModel() ? now.sha256 != wanted.sha256 : !now.isEmpty())
            return true;
    }
    return false;
}

void UmbrielProcessor::writeCurrentRig(juce::ValueTree& sessionTree) const
{
    const std::lock_guard<std::mutex> lock(rigMutex);
    if (currentRigId.isEmpty())
        return;
    sessionTree.setProperty("rigId", currentRigId, nullptr);
    sessionTree.setProperty("rigName", currentRigName, nullptr);
}

void UmbrielProcessor::restoreCurrentRig(const void* data, int sizeInBytes)
{
    clearCurrentRig();
    const auto tree = umbriel::state::parseBlob(data, sizeInBytes);
    const auto id = tree.getProperty("rigId").toString();
    if (!tree.isValid() || id.isEmpty())
        return;
    umbriel::state::RigLibraryEntry entry;
    if (rigLibrary.find(id, entry))
    {
        setCurrentRig(id, entry.rig);
        return;
    }
    const std::lock_guard<std::mutex> lock(rigMutex);
    currentRigId = id; // gone from the library: the name, marked modified
    currentRigName = tree.getProperty("rigName").toString().substring(0, umbriel::state::RigLibrary::maxNameLength);
}
// ---- end N23 --------------------------------------------------------------------------------------------------------

juce::AudioProcessorEditor* UmbrielProcessor::createEditor()
{
    return new UmbrielEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new UmbrielProcessor();
}
