// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

#include "DspCore.h"

// Compressors (13, ruled by 15 §4.4): one feed-forward, log-domain, soft-knee engine (13 §5.1, after Giannoulis,
// Massberg & Reiss 2012) and its two users: Comp (the pedal-style compressor before the split) and Low Glue (the
// one-knob leveller on the clean low band).
//
// Per sample: Low Guard sidechain HPF -> detector (peak, or RMS = one-pole on s^2) -> sliding-max hold -> level in
// dB -> static curve -> attack/release smoothing in dB -> gain. Parameters, coefficients and the release-law history
// update on a fixed 16-sample control grid counted by the engine itself (from reset), and every setter only changes
// a target that the next control tick picks up. So the output is bit-identical however the host chunks its blocks.
//
// The hold (13 §5.3) is the low-B ripple guard: a 30 ms window is longer than half a period of low B (16.2 ms), so
// the detector level is flat on a steady low note and the gain never follows the waveform. A short RMS window
// ripples at 2f on low notes and the hold keeps the crest, so RMS characters read low notes slightly hot (Clean
// about +1.6 dB at 31 Hz); levels are in detector units and calibration measures LN through the same detector.
//
// Threading: prepare() allocates (message thread). Setters are plain writes, so call them on the audio thread before
// process() (the engine wiring reads the parameter atomics there); the meters are std::atomic for the UI.
namespace umbriel::dsp::comp
{
enum class Character
{
    clean,  // "VCA"
    punch,  // "FET"
    smooth, // "Opto"
};

enum class Detector
{
    peak,
    rms,
};

enum class ReleaseLaw
{
    manual, // one branch, the Release time
    dual,   // program-dependent: fast branch + slow branch that only charges on sustained reduction
    opto,   // dual, and the slow branch's release lengthens with recent gain reduction (LA-2A memory)
};

// Detector and release behaviour (13 §3.3, §5.2). Character picks one of these; Low Glue has its own.
struct Ballistics
{
    Detector detector = Detector::rms;
    double rmsMs = 5.0;
    double holdMs = 30.0;
    double attackFloorMs = 0.0;
    double releaseFloorMs = 0.0;
    ReleaseLaw autoLaw = ReleaseLaw::dual; // used when Release is Auto
    double autoWeight = 0.6;               // share of the reduction released by the fast branch
    double autoFastMs = 50.0;
    double autoSlowMs = 500.0;

    static constexpr Ballistics forCharacter(Character c) noexcept
    {
        Ballistics b;
        switch (c)
        {
            case Character::clean: // RMS 5 ms + 30 ms hold; Auto: 60 % at 50 ms, 40 % at 500 ms
                break;
            case Character::punch: // peak + 10 ms hold, 80 ms release floor (a little grit by design)
                b.detector = Detector::peak;
                b.rmsMs = 0.0;
                b.holdMs = 10.0;
                b.releaseFloorMs = 80.0;
                b.autoFastMs = 80.0;
                break;
            case Character::smooth: // RMS 20 ms + 30 ms hold; Auto-opto: half the reduction back in 60 ms
                b.rmsMs = 20.0;
                b.autoLaw = ReleaseLaw::opto;
                b.autoWeight = 0.5;
                b.autoFastMs = 60.0 / 0.69314718055994531; // tau = 60 ms / ln 2
                b.autoSlowMs = 500.0;
                break;
        }
        return b;
    }
};

// The feed-forward engine. Levels and thresholds are in detector units: dB of the detector's power estimate, so a
// sine of peak A reads 20 log10 A with the peak detector and 3.01 dB less with the RMS detector.
class Engine
{
public:
    static constexpr int controlInterval = 16;
    static constexpr double limitRatio = 1000.0; // a ratio at or above this is infinity ("Limit")
    static constexpr double parameterSmoothingSeconds = 0.02;
    static constexpr double enableFadeSeconds = 0.01;
    static constexpr double maxHoldMs = 50.0;
    static constexpr double slowChargeSeconds = 1.0;  // dual/opto slow branch: only sustained reduction charges it
    static constexpr double optoHistorySeconds = 5.0; // leaky integral of the reduction (dB)
    static constexpr double optoHistoryPerDb = 0.3;   // slow release scales by 1 + this x history
    static constexpr double optoMaxSlowMs = 5000.0;
    static constexpr double floorDb = -200.0;

    // Slope of the static curve above the knee: 1 - 1/R (1 at infinity, 0 at 1:1).
    static double slopeOf(double ratio) noexcept
    {
        return ratio >= limitRatio ? 1.0 : 1.0 - 1.0 / std::max(1.0, ratio);
    }

    // Static curve (13 §5.1): gain in dB (<= 0) at detector level levelDb.
    static double staticGainDb(double levelDb, double thresholdDb, double ratio, double kneeDb) noexcept
    {
        return gainForSlope(levelDb, thresholdDb, slopeOf(ratio), std::max(0.0, kneeDb));
    }

    static double gainForSlope(double levelDb, double thresholdDb, double slope, double kneeDb) noexcept
    {
        const double over = levelDb - thresholdDb;
        if (kneeDb > 0.0 && 2.0 * std::abs(over) <= kneeDb)
        {
            const double d = over + 0.5 * kneeDb;
            return -slope * d * d / (2.0 * kneeDb);
        }
        return over > 0.0 ? -slope * over : 0.0;
    }

    // Inverse of the static curve: the threshold, relative to a level L0, that puts grDb of reduction on L0.
    static double thresholdRelForGr(double grDb, double ratio, double kneeDb) noexcept
    {
        const double s = slopeOf(ratio), w = std::max(0.0, kneeDb), a = std::max(0.0, grDb);
        if (s <= 0.0)
            return 0.5 * w;
        if (a >= 0.5 * s * w)
            return -a / s;
        return 0.5 * w - std::sqrt(2.0 * w * a / s);
    }

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        holdCapacity = (int) std::ceil(maxHoldMs * 1.0e-3 * sampleRate) + 2;
        holdValues.assign((size_t) holdCapacity, 0.0);
        holdIndex.assign((size_t) holdCapacity, 0);
        const double tickRate = sampleRate / controlInterval;
        for (auto* s : { &threshold, &slope, &knee, &autoGainRef, &mix, &outputDb, &autoGainAmount })
            s->prepare(tickRate, parameterSmoothingSeconds, 1.0e-7);
        lowGuardLog2.prepare(tickRate, parameterSmoothingSeconds, 1.0e-7);
        chargeCoeff = std::exp(-1.0 / (slowChargeSeconds * sampleRate));
        historyCoeff = std::exp(-(double) controlInterval / (optoHistorySeconds * sampleRate));
        enableStep = controlInterval / (enableFadeSeconds * sampleRate);
        reset();
    }

    // Clears the signal state and restarts the control grid; settings jump to their targets.
    void reset() noexcept
    {
        for (auto* s : { &threshold, &slope, &knee, &autoGainRef, &mix, &outputDb, &lowGuardLog2, &autoGainAmount })
            s->snapToTarget();
        enableGain = enableTarget ? 1.0 : 0.0;
        clearSignalState();
        tickPhase = 0;
        sampleIndex = 0;
        updateLowGuardCoeffs();
    }

    // Settings. Non-finite values are ignored; every change lands on the next control tick.
    void setThresholdDb(double db) noexcept { setIfFinite(threshold, db); }
    void setRatio(double ratio) noexcept
    {
        if (std::isfinite(ratio))
            slope.setTarget(slopeOf(ratio));
    }
    void setKneeDb(double db) noexcept
    {
        if (std::isfinite(db))
            knee.setTarget(std::max(0.0, db));
    }
    void setAttackMs(double ms) noexcept
    {
        if (std::isfinite(ms))
            attackMs = std::max(0.01, ms);
    }
    void setReleaseMs(double ms) noexcept
    {
        if (std::isfinite(ms))
            releaseMs = std::max(1.0, ms);
    }
    void setAutoRelease(bool shouldBeAuto) noexcept { autoRelease = shouldBeAuto; }
    void setBallistics(const Ballistics& b) noexcept
    {
        if (std::isfinite(b.rmsMs) && std::isfinite(b.holdMs) && std::isfinite(b.attackFloorMs)
            && std::isfinite(b.releaseFloorMs) && std::isfinite(b.autoWeight) && std::isfinite(b.autoFastMs)
            && std::isfinite(b.autoSlowMs))
            ballistics = b;
    }
    void setCharacter(Character c) noexcept { setBallistics(Ballistics::forCharacter(c)); }
    void setLowGuardEnabled(bool on) noexcept { lowGuardOn = on; }
    void setLowGuardHz(double hz) noexcept
    {
        if (std::isfinite(hz) && hz > 0.0)
            lowGuardLog2.setTarget(std::log2(hz));
    }
    void setSidechainListen(bool on) noexcept { listen = on; }
    void setMix(double wet) noexcept
    {
        if (std::isfinite(wet))
            mix.setTarget(std::clamp(wet, 0.0, 1.0));
    }
    // Auto gain: makeup = -staticGain(reference), so a note at the reference level comes out at its own level.
    // Switching it glides the makeup (in dB) like the other settings, so it never steps.
    void setAutoGain(bool on) noexcept { autoGainAmount.setTarget(on ? 1.0 : 0.0); }
    void setAutoGainReferenceDb(double db) noexcept { setIfFinite(autoGainRef, db); }
    void setOutputDb(double db) noexcept { setIfFinite(outputDb, db); }
    // Bypass with a 10 ms crossfade; the detector keeps running while off, so engaging never "grabs".
    void setEnabled(bool on) noexcept { enableTarget = on; }

    void process(float* io, int numSamples) noexcept
    {
        double maxGr = 0.0, maxLevel = floorDb;
        for (int i = 0; i < numSamples; ++i)
        {
            if (tickPhase == 0)
                controlTick();
            tickPhase = (tickPhase + 1) & (controlInterval - 1);

            const double x = io[i];
            const double filtered = sidechainHpf.tick(lowGuardCoeffs, x).high;
            const double s = active.lowGuardOn ? filtered : x;
            const double s2 = s * s;
            power = active.ballistics.detector == Detector::rms ? s2 + rmsCoeff * (power - s2) : s2;
            if (power < denormalThreshold)
                power = 0.0;
            const double held = holdPush(power);
            const double level = held > 0.0 ? 10.0 * std::log10(held) : floorDb;

            const double target = -gainForSlope(level, tickThreshold, tickSlope, tickKnee);
            fast = smooth(fast, target, attackCoeff, fastReleaseCoeff);
            double gr = fast;
            if (law != ReleaseLaw::manual)
            {
                slow = smooth(slow, target, chargeCoeff, slowReleaseCoeff);
                gr = std::max(fast, slowShare * slow);
            }

            const double wet = gr > 0.0 ? x * makeupGain * std::pow(10.0, -0.05 * gr) : x * makeupGain;
            const double y = active.listen ? s : tickOutput * (tickMix * wet + (1.0 - tickMix) * x);
            io[i] = (float) (x + enableGain * (y - x));

            maxGr = std::max(maxGr, gr);
            maxLevel = std::max(maxLevel, level);
            ++sampleIndex;
        }
        blockMaxGrDb.store((float) maxGr, std::memory_order_relaxed);
        blockLevelDb.store((float) maxLevel, std::memory_order_relaxed);
    }

    int latencySamples() const noexcept { return 0; }

    // Meters (13 §4.3): the largest gain reduction (dB, >= 0) and detector level (dB) of the last processed block.
    float getBlockMaxGainReductionDb() const noexcept { return blockMaxGrDb.load(std::memory_order_relaxed); }
    float getBlockMaxLevelDb() const noexcept { return blockLevelDb.load(std::memory_order_relaxed); }

    // True once after the detector state went non-finite (NaN/Inf input) and was reset.
    bool consumeNonFiniteReset() noexcept
    {
        const bool was = nonFiniteReset;
        nonFiniteReset = false;
        return was;
    }

    // Test hooks.
    double getCurrentGainReductionDb() const noexcept
    {
        return law != ReleaseLaw::manual ? std::max(fast, slowShare * slow) : fast;
    }
    double getOptoHistoryDb() const noexcept { return history; }
    bool signalStateIsZero() const noexcept
    {
        return power == 0.0 && fast == 0.0 && slow == 0.0 && history == 0.0 && holdValues[(size_t) holdHead] == 0.0;
    }

private:
    struct Discrete
    {
        Ballistics ballistics;
        bool lowGuardOn = true, listen = false;
    };

    static void setIfFinite(Smoother& s, double v) noexcept
    {
        if (std::isfinite(v))
            s.setTarget(v);
    }

    static double smooth(double r, double target, double attack, double release) noexcept
    {
        const double next = target + (target > r ? attack : release) * (r - target);
        return next < 1.0e-9 ? 0.0 : next;
    }

    double coeffForMs(double ms) const noexcept { return ms > 0.0 ? std::exp(-1000.0 / (ms * sampleRate)) : 0.0; }

    void clearSignalState() noexcept
    {
        sidechainHpf.reset();
        power = fast = slow = history = 0.0;
        holdHead = 0;
        holdCount = 0;
        std::fill(holdValues.begin(), holdValues.end(), 0.0);
    }

    void updateLowGuardCoeffs() noexcept
    {
        if (sampleRate > 0.0)
            lowGuardCoeffs = SvfCoeffs::make(std::exp2(lowGuardLog2.getCurrent()), 1.0 / std::sqrt(2.0), sampleRate);
    }

    // Sliding maximum over the last holdSamples samples (monotonic queue in a ring; O(1) amortised).
    double holdPush(double v) noexcept
    {
        while (holdCount > 0)
        {
            int back = holdHead + holdCount - 1;
            if (back >= holdCapacity)
                back -= holdCapacity;
            if (holdValues[(size_t) back] > v)
                break;
            --holdCount;
        }
        int pos = holdHead + holdCount;
        if (pos >= holdCapacity)
            pos -= holdCapacity;
        holdValues[(size_t) pos] = v;
        holdIndex[(size_t) pos] = sampleIndex;
        ++holdCount;
        while (holdIndex[(size_t) holdHead] + (std::uint64_t) holdSamples <= sampleIndex)
        {
            if (++holdHead == holdCapacity)
                holdHead = 0;
            --holdCount;
        }
        return holdValues[(size_t) holdHead];
    }

    void controlTick() noexcept
    {
        if (!(std::isfinite(power) && std::isfinite(fast) && std::isfinite(slow) && std::isfinite(history)
              && std::isfinite(holdValues[(size_t) holdHead])))
        {
            clearSignalState();
            nonFiniteReset = true;
        }

        active.ballistics = ballistics;
        active.lowGuardOn = lowGuardOn;
        active.listen = listen;
        const Ballistics& b = active.ballistics;

        tickThreshold = threshold.next();
        tickSlope = slope.next();
        tickKnee = knee.next();
        const double ref = autoGainRef.next();
        tickMix = mix.next();
        tickOutput = std::pow(10.0, 0.05 * outputDb.next());
        const double autoGainShare = autoGainAmount.next();
        makeupGain = autoGainShare > 0.0
                         ? std::pow(10.0, -0.05 * autoGainShare * gainForSlope(ref, tickThreshold, tickSlope, tickKnee))
                         : 1.0;
        if (lowGuardLog2.isSmoothing())
        {
            lowGuardLog2.next();
            updateLowGuardCoeffs();
        }
        const double enableGoal = enableTarget ? 1.0 : 0.0;
        enableGain = enableGain < enableGoal ? std::min(enableGoal, enableGain + enableStep)
                                             : std::max(enableGoal, enableGain - enableStep);

        rmsCoeff = coeffForMs(b.rmsMs);
        holdSamples = std::clamp((int) std::lround(b.holdMs * 1.0e-3 * sampleRate), 1, holdCapacity - 2);
        attackCoeff = coeffForMs(std::max(attackMs, b.attackFloorMs));

        law = autoRelease ? b.autoLaw : ReleaseLaw::manual;
        const double newShare = law == ReleaseLaw::manual ? 0.0 : std::clamp(1.0 - b.autoWeight, 0.0, 1.0);
        if (newShare != slowShare)
        {
            // Law or weight switched mid-release: carry the reduction over so the gain doesn't step.
            if (newShare > 0.0)
            {
                slow *= slowShare / newShare;
            }
            else
            {
                fast = std::max(fast, slowShare * slow);
                slow = 0.0;
            }
            slowShare = newShare;
        }
        if (law == ReleaseLaw::manual)
        {
            fastReleaseCoeff = coeffForMs(std::max(releaseMs, b.releaseFloorMs));
            slow = 0.0;
            history = 0.0;
        }
        else
        {
            fastReleaseCoeff = coeffForMs(std::max(b.autoFastMs, b.releaseFloorMs));
            double slowMs = b.autoSlowMs;
            if (law == ReleaseLaw::opto)
            {
                const double gr = std::max(fast, slowShare * slow);
                history = gr + historyCoeff * (history - gr);
                // Flush only once the reduction is gone: each tick adds just gr x 6.7e-5, so flushing a small
                // history while compressing would keep it at zero. The tail still reaches zero in under a minute.
                if (gr == 0.0 && history < 1.0e-3)
                    history = 0.0;
                slowMs = std::min(optoMaxSlowMs, slowMs * (1.0 + optoHistoryPerDb * history));
            }
            else
            {
                history = 0.0;
            }
            slowReleaseCoeff = coeffForMs(std::max(slowMs, b.releaseFloorMs));
        }
    }

    double sampleRate = 0.0;

    // Targets, written by the setters.
    Smoother threshold { -20.0 }, slope { slopeOf(4.0) }, knee { 6.0 }, autoGainRef { -18.0 }, mix { 1.0 },
        outputDb { 0.0 }, lowGuardLog2 { std::log2(80.0) }, autoGainAmount { 0.0 };
    double attackMs = 10.0, releaseMs = 100.0;
    bool autoRelease = false, lowGuardOn = true, listen = false, enableTarget = true;
    Ballistics ballistics;

    // Values in force between two control ticks.
    Discrete active;
    ReleaseLaw law = ReleaseLaw::manual;
    double tickThreshold = -20.0, tickSlope = 0.75, tickKnee = 6.0, tickMix = 1.0, tickOutput = 1.0, makeupGain = 1.0;
    double attackCoeff = 0.0, fastReleaseCoeff = 0.0, slowReleaseCoeff = 0.0, chargeCoeff = 0.0, rmsCoeff = 0.0;
    double slowShare = 0.0, historyCoeff = 0.0, enableGain = 1.0, enableStep = 1.0;
    int holdSamples = 1;
    SvfCoeffs lowGuardCoeffs;

    // Signal state.
    SvfState sidechainHpf;
    double power = 0.0, fast = 0.0, slow = 0.0, history = 0.0;
    std::vector<double> holdValues { 0.0 };
    std::vector<std::uint64_t> holdIndex { 0 };
    int holdCapacity = 1, holdHead = 0, holdCount = 0;
    int tickPhase = 0;
    std::uint64_t sampleIndex = 0;
    bool nonFiniteReset = false;

    std::atomic<float> blockMaxGrDb { 0.0f }, blockLevelDb { (float) floorDb };
};

// Everything a Comp rig or preset stores (13 §3.2, physical units). Amount is a view: it is turned into the
// threshold relative to the loudest note (LN) through the static curve when applied.
struct CompSettings
{
    Character character = Character::smooth;
    double ratio = 3.0, kneeDb = 12.0, attackMs = 10.0, releaseMs = 100.0;
    bool autoRelease = true;
    double amountDb = 6.0;
    double mix = 1.0;
    bool lowGuardOn = true;
    double lowGuardHz = 80.0;
    bool autoGain = true;
    double outputDb = 0.0;
};

// Style macros (13 §3.3; 15 §4.4 labels Smooth / Punch / Clean, subtitles Opto / FET / VCA).
constexpr CompSettings styleDefaults(Character c) noexcept
{
    CompSettings s;
    s.character = c;
    switch (c)
    {
        case Character::smooth:
            s.ratio = 3.0;
            s.kneeDb = 12.0;
            s.attackMs = 10.0;
            s.autoRelease = true;
            break;
        case Character::punch:
            s.ratio = 4.0;
            s.kneeDb = 3.0;
            s.attackMs = 12.0;
            s.releaseMs = 100.0;
            s.autoRelease = false;
            break;
        case Character::clean:
            s.ratio = 4.0;
            s.kneeDb = 6.0;
            s.attackMs = 3.0;
            s.autoRelease = true;
            break;
    }
    return s;
}

struct CompPreset
{
    const char* name;
    CompSettings settings;
};

// The six 1.0 factory presets (13 §3.3 without Bus Glue, which needs Post; 15 §4.4). Starting values, to be tuned
// by ear on the reference DIs.
constexpr std::array<CompPreset, 6> makeFactoryPresets() noexcept
{
    std::array<CompPreset, 6> p {};
    p[0] = { "Even Fingers", styleDefaults(Character::smooth) };
    p[0].settings.amountDb = 4.0;

    p[1] = { "Pick", styleDefaults(Character::punch) };
    p[1].settings.amountDb = 6.0;
    p[1].settings.attackMs = 8.0;

    p[2] = { "Slap - tame", styleDefaults(Character::clean) };
    p[2].settings.ratio = 10.0;
    p[2].settings.amountDb = 10.0;
    p[2].settings.attackMs = 1.0;

    // 13 lists a 60 ms release, below Punch's 80 ms low-B floor (13 §5.3), so it is stored as the 80 ms it plays.
    p[3] = { "Slap - snap", styleDefaults(Character::punch) };
    p[3].settings.ratio = 10.0;
    p[3].settings.attackMs = 25.0;
    p[3].settings.releaseMs = 80.0;

    p[4] = { "Squash & Blend", styleDefaults(Character::punch) };
    p[4].settings.ratio = 20.0;
    p[4].settings.amountDb = 15.0;
    p[4].settings.mix = 0.45;

    p[5] = { "Leveler", styleDefaults(Character::smooth) };
    p[5].settings.ratio = Engine::limitRatio;
    p[5].settings.amountDb = 8.0;
    return p;
}

inline constexpr std::array<CompPreset, 6> factoryPresets = makeFactoryPresets();

// Comp: the pedal-style compressor, Pre (full range, before the split). Pure DSP; parameter wiring is N10.
class Compressor
{
public:
    static constexpr double maxAmountDb = 20.0;
    static constexpr double minThresholdRelDb = -40.0, maxThresholdRelDb = 6.0;
    static constexpr double maxFiniteRatio = 20.0;
    static constexpr double maxKneeDb = 18.0;
    static constexpr double minAttackMs = 0.1, maxAttackMs = 100.0;
    static constexpr double minReleaseMs = 30.0, maxReleaseMs = 2000.0;
    static constexpr double minLowGuardHz = 20.0, maxLowGuardHz = 400.0;
    static constexpr double maxOutputDb = 12.0;
    static constexpr double uncalibratedLoudestNoteDb = -12.0; // 13 §4.1 fallback until calibration (N14)
    static constexpr double defaultTypicalBelowLoudestDb = -6.0;

    Compressor() { applySettings(CompSettings {}); }

    void prepare(double sampleRate, int maxBlockSize) { engine.prepare(sampleRate, maxBlockSize); }
    void reset() noexcept { engine.reset(); }
    void process(float* io, int numSamples) noexcept { engine.process(io, numSamples); }
    int latencySamples() const noexcept { return 0; }

    // Calibration (13 §4.1), in detector units. The typical level keeps its offset from LN unless set itself.
    void setLoudestNoteDb(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        loudestNoteDb = db;
        updateLevels();
    }
    void setTypicalLevelDb(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        typicalRelDb = db - loudestNoteDb;
        updateLevels();
    }
    double getLoudestNoteDb() const noexcept { return loudestNoteDb; }

    void setEnabled(bool on) noexcept { engine.setEnabled(on); }

    // Amount: dB of gain reduction on the loudest note. Sets the threshold through the current ratio and knee.
    void setAmountDb(double db) noexcept
    {
        if (std::isfinite(db))
            setThresholdRelDb(Engine::thresholdRelForGr(std::clamp(db, 0.0, maxAmountDb), ratio, kneeDb));
    }
    double getAmountDb() const noexcept { return -Engine::staticGainDb(0.0, thresholdRelDb, ratio, kneeDb); }

    // Style: the macro of 13 §3.3. Keeps the Amount.
    void setStyle(Character c) noexcept
    {
        const double amount = getAmountDb();
        const auto s = styleDefaults(c);
        setCharacter(s.character);
        setRatio(s.ratio);
        setKneeDb(s.kneeDb);
        setAttackMs(s.attackMs);
        setReleaseMs(s.releaseMs);
        setAutoRelease(s.autoRelease);
        setAmountDb(amount);
    }

    void setThresholdRelDb(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        thresholdRelDb = std::clamp(db, minThresholdRelDb, maxThresholdRelDb);
        updateLevels();
    }
    double getThresholdRelDb() const noexcept { return thresholdRelDb; }

    // 1:1 .. 20:1; Engine::limitRatio (or more) is infinity.
    void setRatio(double r) noexcept
    {
        if (!std::isfinite(r))
            return;
        ratio = r >= Engine::limitRatio ? Engine::limitRatio : std::clamp(r, 1.0, maxFiniteRatio);
        engine.setRatio(ratio);
    }
    double getRatio() const noexcept { return ratio; }

    void setKneeDb(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        kneeDb = std::clamp(db, 0.0, maxKneeDb);
        engine.setKneeDb(kneeDb);
    }
    void setAttackMs(double ms) noexcept
    {
        if (std::isfinite(ms))
            engine.setAttackMs(std::clamp(ms, minAttackMs, maxAttackMs));
    }
    void setReleaseMs(double ms) noexcept
    {
        if (std::isfinite(ms))
            engine.setReleaseMs(std::clamp(ms, minReleaseMs, maxReleaseMs));
    }
    void setAutoRelease(bool on) noexcept { engine.setAutoRelease(on); }
    void setCharacter(Character c) noexcept { engine.setCharacter(c); }
    void setMix(double wet) noexcept { engine.setMix(wet); }
    void setLowGuardEnabled(bool on) noexcept { engine.setLowGuardEnabled(on); }
    void setLowGuardHz(double hz) noexcept
    {
        if (std::isfinite(hz))
            engine.setLowGuardHz(std::clamp(hz, minLowGuardHz, maxLowGuardHz));
    }
    void setSidechainListen(bool on) noexcept { engine.setSidechainListen(on); }
    void setAutoGain(bool on) noexcept { engine.setAutoGain(on); }
    void setOutputDb(double db) noexcept
    {
        if (std::isfinite(db))
            engine.setOutputDb(std::clamp(db, -maxOutputDb, maxOutputDb));
    }

    void applySettings(const CompSettings& s) noexcept
    {
        setCharacter(s.character);
        setRatio(s.ratio);
        setKneeDb(s.kneeDb);
        setAttackMs(s.attackMs);
        setReleaseMs(s.releaseMs);
        setAutoRelease(s.autoRelease);
        setMix(s.mix);
        setLowGuardEnabled(s.lowGuardOn);
        setLowGuardHz(s.lowGuardHz);
        setAutoGain(s.autoGain);
        setOutputDb(s.outputDb);
        setAmountDb(s.amountDb); // last: it depends on ratio and knee
    }

    float getBlockMaxGainReductionDb() const noexcept { return engine.getBlockMaxGainReductionDb(); }
    float getBlockMaxLevelDb() const noexcept { return engine.getBlockMaxLevelDb(); }
    bool consumeNonFiniteReset() noexcept { return engine.consumeNonFiniteReset(); }

    Engine& getEngine() noexcept { return engine; }
    const Engine& getEngine() const noexcept { return engine; }

private:
    void updateLevels() noexcept
    {
        engine.setThresholdDb(loudestNoteDb + thresholdRelDb);
        engine.setAutoGainReferenceDb(loudestNoteDb + typicalRelDb);
    }

    Engine engine;
    double loudestNoteDb = uncalibratedLoudestNoteDb, typicalRelDb = defaultTypicalBelowLoudestDb;
    double thresholdRelDb = 0.0, ratio = 3.0, kneeDb = 12.0;
};

// Low Glue: the one-knob leveller on the split's clean low band (13 §3.4). No Low Guard (the band is already below
// the split) and no Mix (the low-band level is the blend). Auto gain is always on.
class LowGlue
{
public:
    static constexpr double maxGrDb = 10.0, minKnobRatio = 2.0, maxKnobRatio = 6.0, kneeDb = 6.0;
    static constexpr double minAttackMs = 10.0, maxAttackMs = 100.0, defaultAttackMs = 25.0;
    static constexpr double minReleaseMs = 60.0, maxReleaseMs = 2000.0;
    static constexpr double maxRatio = 10.0, maxTrimDb = 12.0;
    static constexpr double defaultPercent = 30.0;

    static constexpr Ballistics ballistics() noexcept
    {
        Ballistics b;
        b.detector = Detector::rms;
        b.rmsMs = 10.0;
        b.holdMs = 30.0;
        b.attackFloorMs = minAttackMs; // protects 31-60 Hz waveforms
        b.autoLaw = ReleaseLaw::dual;
        b.autoWeight = 0.6;
        b.autoFastMs = 120.0;
        b.autoSlowMs = 800.0;
        return b;
    }

    LowGlue()
    {
        engine.setBallistics(ballistics());
        engine.setLowGuardEnabled(false);
        engine.setMix(1.0);
        engine.setAutoGain(true);
        engine.setAutoRelease(true);
        engine.setKneeDb(kneeDb);
        engine.setAttackMs(defaultAttackMs);
        setAmountPercent(defaultPercent);
    }

    void prepare(double sampleRate, int maxBlockSize) { engine.prepare(sampleRate, maxBlockSize); }
    void reset() noexcept { engine.reset(); }
    void process(float* io, int numSamples) noexcept { engine.process(io, numSamples); }
    int latencySamples() const noexcept { return 0; }

    void setEnabled(bool on) noexcept { engine.setEnabled(on); }

    // LN-low: the loudest note after the split's low-pass, in detector units (N14; -12 until calibrated).
    void setLoudestNoteDb(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        loudestNoteDb = db;
        updateLevels();
    }

    // The knob: 0-100 % = 0-10 dB on LN-low, ratio 2:1 -> 6:1.
    void setAmountPercent(double percent) noexcept
    {
        if (!std::isfinite(percent))
            return;
        const double p = std::clamp(percent, 0.0, 100.0) / 100.0;
        setRatio(minKnobRatio + (maxKnobRatio - minKnobRatio) * p);
        setThresholdRelDb(Engine::thresholdRelForGr(maxGrDb * p, ratio, kneeDb));
    }

    // Advanced layer.
    void setThresholdRelDb(double db) noexcept
    {
        if (!std::isfinite(db))
            return;
        thresholdRelDb = std::clamp(db, -40.0, 6.0);
        updateLevels();
    }
    void setRatio(double r) noexcept
    {
        if (!std::isfinite(r))
            return;
        ratio = std::clamp(r, 1.0, maxRatio);
        engine.setRatio(ratio);
    }
    void setAttackMs(double ms) noexcept
    {
        if (std::isfinite(ms))
            engine.setAttackMs(std::clamp(ms, minAttackMs, maxAttackMs));
    }
    void setReleaseMs(double ms) noexcept
    {
        if (std::isfinite(ms))
            engine.setReleaseMs(std::clamp(ms, minReleaseMs, maxReleaseMs));
    }
    void setAutoRelease(bool on) noexcept { engine.setAutoRelease(on); }
    void setMakeupTrimDb(double db) noexcept
    {
        if (std::isfinite(db))
            engine.setOutputDb(std::clamp(db, -maxTrimDb, maxTrimDb));
    }

    double getAmountDb() const noexcept { return -Engine::staticGainDb(0.0, thresholdRelDb, ratio, kneeDb); }
    float getBlockMaxGainReductionDb() const noexcept { return engine.getBlockMaxGainReductionDb(); }
    float getBlockMaxLevelDb() const noexcept { return engine.getBlockMaxLevelDb(); }
    bool consumeNonFiniteReset() noexcept { return engine.consumeNonFiniteReset(); }

    Engine& getEngine() noexcept { return engine; }

private:
    void updateLevels() noexcept
    {
        engine.setThresholdDb(loudestNoteDb + thresholdRelDb);
        engine.setAutoGainReferenceDb(loudestNoteDb + Compressor::defaultTypicalBelowLoudestDb);
    }

    Engine engine;
    double loudestNoteDb = Compressor::uncalibratedLoudestNoteDb, thresholdRelDb = 0.0, ratio = 2.0;
};
} // namespace umbriel::dsp::comp
