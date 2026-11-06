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

// Envelope filter (16, ruled by 15 §4.11): a pure DSP block, mono, in place, zero added latency. The engine (N33W)
// places it after the Comp and before the Split, with its detector fed from the pre-comp tap.
//
// Per sample: detector (optional low cut -> full-wave rectifier -> 40 ms sliding-max hold -> attack/release ->
// optional 15 ms one-pole) and a TPT ladder fed through the Saturation pre-shaper: four TPT one-poles in a loop with
// feedback k, solved without a unit delay (Zavalishin), with a bounded tanh-like shaper on the loop input solved by a
// fixed two Newton steps. The voicings are output taps of the one loop: LP4 = y4, LP2 = y2, BP2 = 2 (y1 - y2).
//
// Sweep is relative to the calibrated loudest note (LN): m = E / E_LN, fc = Cutoff * 2^(dir * Sweep * soft(m)), so
// LN opens the filter exactly Sweep octaves on any bass. Mapping, knob smoothing and coefficients update on a
// 4-sample control grid counted from reset(); g, k and the gains are exact at each grid point and ramp linearly
// between, so the output is bit-identical however the host chunks its blocks (control lags one grid step, audio
// isn't delayed). Setters only change targets that the next control tick picks up. The grid is 4 samples, not 16,
// because at Fast, Sweep 5 and k = 3.9 the linear ramps across a 16-sample step left a -52 dB residual against a
// per-sample-exact control (16 §7 "No clicks" asks for -60 dB); 4 samples gives -78 dB for about 20 ns/sample more.
//
// No self-oscillation: k stays below the linear oscillation point (k = 4) and is further capped so the ring of the
// resonance decays with a time constant of at most maxRingSeconds at the current cutoff (at a 30 Hz cutoff an
// uncapped k = 3.95 would ring for seconds). The loop-input shaper is bounded, so the output is bounded at any
// setting. Bass keep scales the low-pass output by 1 + c k, so the passband stays at unity at any resonance. It sits
// after the loop, not on its input: there it would drive the resonant peak (loop gain (1 + k) / (1 - k/4), 36x at
// k = 3.5) far into the shaper, and without oversampling that hard clipping folds back as aliasing.
//
// Saturation is LN-relative and drives a second, identical shaper ahead of the loop (LN reaches it at preDrive). The
// loop shaper's own drive is fixed at loopDrivePerLoopGain x (1 + k): that bounds the resonant peak (its ceiling is
// LN / drive) when Bass keep multiplies it, and keeps the resonance from clipping harder as Saturation rises. Inside
// the loop, Saturation couldn't do both: at Resonance 7 the drive floor and the aliasing bound leave it about 1 dB of
// range, and the feedback linearises the passband besides. The makeup brings a passband note at LN back to its level.
//
// Threading: prepare() allocates; call it off the audio thread while nothing is processing. Everything else is
// real-time safe and belongs to the audio thread. The setters write plain structs that the next control tick reads, so
// the owner calls them from its parameter snapshot right before process(), never from the UI or message thread.
// getSettings(), getCalibration() and the test hooks (getEffectiveFeedback, getBassKeepGain, getWetGain,
// signalStateIsZero) read that same plain state: audio thread only (or while nothing is processing). getCutoffHz()
// and getEnvelope() are relaxed atomics published at the end of each process() call, so an editor may poll them from
// any thread.
namespace umbriel::dsp::envf
{
enum class Sound
{
    funk,
    growl,
    tuba,
    subtle,
};

enum class Voicing
{
    lowPass,
    bandPass,
};

enum class Slope
{
    deep,   // 4-pole low-pass
    bright, // 2-pole low-pass (band-pass is always 2-pole)
};

enum class Response
{
    smooth,
    fast,
    manual, // attackMs / releaseMs
};

enum class Direction
{
    up,
    down,
};

enum class Curve
{
    classic, // linear in amplitude: -6 dB re LN opens half the sweep
    even,    // linear in dB over 30 dB
};

// Everything a Sound or rig stores, in physical units (16 §5). Out-of-range values are clamped, non-finite ones
// ignored field by field.
struct Settings
{
    Sound sound = Sound::funk; // the label; the fields below are what sounds
    Voicing voicing = Voicing::bandPass;
    Slope slope = Slope::bright;
    Response response = Response::fast;
    double attackMs = 0.7, releaseMs = 60.0; // Response::manual: 0.3-50 ms, 20-2000 ms
    Direction direction = Direction::up;
    double sweepOct = 3.0;       // 0-5 octaves opened by the loudest note
    double cutoffHz = 300.0;     // 30 Hz - 12 kHz, where the filter rests
    double resonance = 7.0;      // 0-10 (8-10 stay at the 1.0 cap; reserved for a later self-oscillate option)
    double mix = 0.6;            // 0-1, filtered share
    double saturation = 0.1;     // 0-1, LN-relative drive into the pre-shaper
    double bassKeep = 1.0;       // 0-1 (0 = vintage passband loss of 1/(1 + k))
    double sensitivityDb = 0.0;  // -24..+12 dB re LN (+ = play harder for the same sweep)
    Curve curve = Curve::classic;
    double detectorLowCutHz = 0.0; // 0 = off, else 20-400 Hz
    double outputDb = 0.0;         // -12..+12 dB
};

// The four Sounds (16 §5.1). Starting values, to be tuned by ear with Peter.
constexpr Settings soundDefaults(Sound s) noexcept
{
    Settings p;
    p.sound = s;
    switch (s)
    {
        case Sound::funk: // band-pass + dry: the in-phase peak keeps the lows and the quack
            break;
        case Sound::growl: // deep low-pass, smooth, saturated
            p.voicing = Voicing::lowPass;
            p.slope = Slope::deep;
            p.response = Response::smooth;
            p.cutoffHz = 110.0;
            p.sweepOct = 3.5;
            p.resonance = 7.0;
            p.saturation = 0.6;
            p.mix = 1.0;
            break;
        case Sound::tuba:
            p.voicing = Voicing::lowPass;
            p.slope = Slope::deep;
            p.response = Response::smooth;
            p.cutoffHz = 80.0;
            p.sweepOct = 2.5;
            p.resonance = 1.0;
            p.saturation = 0.7;
            p.mix = 1.0;
            break;
        case Sound::subtle: // always-on touch brightness
            p.voicing = Voicing::lowPass;
            p.slope = Slope::bright;
            p.response = Response::fast;
            p.cutoffHz = 400.0;
            p.sweepOct = 2.0;
            p.resonance = 2.0;
            p.saturation = 0.0;
            p.mix = 0.7;
            break;
    }
    return p;
}

// Calibration (16 §4), stored in the bass profile, never in rigs. Detector levels are dB of the follower's output
// (peak units: a steady sine of peak A reads 20 log10 A) for the LN snippet, one per envelope speed; audioDb is the
// LN peak at the filter's audio input (after the Comp), the reference for Saturation.
struct Calibration
{
    static constexpr double uncalibratedDb = -12.0; // like the Comp, until "play your loudest note"
    double smoothDb = uncalibratedDb, fastDb = uncalibratedDb, audioDb = uncalibratedDb;
};

// The calibration for every Detector low cut: E_LN is the LN as the detector hears it, so with the low cut it has. The
// snippet is measured once with the low cut Off and once per point of a fixed log-spaced grid (20 Hz .. 400 Hz, the
// control's range, about 1/3 octave apart); at() interpolates in log frequency. audioDb doesn't depend on the low cut.
// Measured at the comp input; the engine adds Comp's gain at LN where the filter hears the comp output (16 §4).
struct CalibrationTable
{
    static constexpr int numLowCuts = 14;
    static constexpr double minLowCutHz = 20.0, maxLowCutHz = 400.0;
    static double lowCutHzAt(int k) noexcept
    {
        return minLowCutHz * std::pow(maxLowCutHz / minLowCutHz, (double) k / (double) (numLowCuts - 1));
    }

    Calibration off; // no low cut (and audioDb)
    std::array<double, numLowCuts> smoothDb {}, fastDb {};

    CalibrationTable() noexcept { setAll(Calibration::uncalibratedDb); }
    // Every entry at db (uncalibrated, or a calibrated profile without a snippet: only its peak is known).
    static CalibrationTable uniform(double db) noexcept
    {
        CalibrationTable t;
        t.setAll(db);
        return t;
    }

    // lowCutHz <= 0 (or NaN) is Off; otherwise clamped to the grid's range.
    Calibration at(double lowCutHz) const noexcept
    {
        if (!(lowCutHz > 0.0))
            return off;
        const double x = std::log(std::clamp(lowCutHz, minLowCutHz, maxLowCutHz) / minLowCutHz)
                         / std::log(maxLowCutHz / minLowCutHz) * (numLowCuts - 1);
        const int k = std::clamp((int) std::floor(x), 0, numLowCuts - 2);
        const double t = x - k;
        Calibration c = off;
        c.smoothDb = smoothDb[(size_t) k] + t * (smoothDb[(size_t) k + 1] - smoothDb[(size_t) k]);
        c.fastDb = fastDb[(size_t) k] + t * (fastDb[(size_t) k + 1] - fastDb[(size_t) k]);
        return c;
    }

private:
    void setAll(double db) noexcept
    {
        off.smoothDb = off.fastDb = off.audioDb = db;
        smoothDb.fill(db);
        fastDb.fill(db);
    }
};

// Envelope follower: optional low cut, full-wave rectifier, sliding-max hold (longer than one period of drop A, so a
// sustained low note doesn't ripple the cutoff), attack/release in linear amplitude, then an optional one-pole.
class Follower
{
public:
    static constexpr double holdMs = 40.0;
    static constexpr double smoothAttackMs = 6.0, smoothReleaseMs = 180.0, smoothPostMs = 15.0;
    static constexpr double fastAttackMs = 0.7, fastReleaseMs = 60.0;

    void prepare(double sampleRateToUse)
    {
        sampleRate = sampleRateToUse;
        holdSamples = std::max(1, (int) std::lround(holdMs * 1.0e-3 * sampleRate));
        holdCapacity = holdSamples + 2;
        holdValues.assign((size_t) holdCapacity, 0.0);
        holdIndex.assign((size_t) holdCapacity, 0);
        setTimes(attackMs, releaseMs, postMs);
        setLowCutHz(lowCutHz);
        reset();
    }

    // Time constants (63 % points) of each stage; postMs = 0 bypasses the one-pole.
    void setTimes(double attack, double release, double post) noexcept
    {
        if (!(std::isfinite(attack) && std::isfinite(release) && std::isfinite(post)))
            return;
        attackMs = attack;
        releaseMs = release;
        postMs = post;
        attackCoeff = coeffForMs(attackMs);
        releaseCoeff = coeffForMs(releaseMs);
        postCoeff = coeffForMs(postMs);
    }

    // 2nd-order Butterworth high-pass on the detector; hz <= 0 is off.
    void setLowCutHz(double hz) noexcept
    {
        if (!std::isfinite(hz))
            return;
        lowCutHz = hz > 0.0 ? std::clamp(hz, 20.0, 400.0) : 0.0;
        if (sampleRate > 0.0)
            lowCut = SvfCoeffs::make(lowCutHz > 0.0 ? lowCutHz : 20.0, 1.0 / std::sqrt(2.0), sampleRate);
    }

    void reset() noexcept
    {
        hpf.reset();
        env = post = 0.0;
        holdHead = holdCount = 0;
        sampleIndex = 0;
        std::fill(holdValues.begin(), holdValues.end(), 0.0);
        std::fill(holdIndex.begin(), holdIndex.end(), (std::uint64_t) 0);
    }

    double tick(double x) noexcept
    {
        const double filtered = hpf.tick(lowCut, x).high; // always run, so switching the low cut on starts warm
        const double held = holdPush(std::abs(lowCutHz > 0.0 ? filtered : x));
        env = held + (held > env ? attackCoeff : releaseCoeff) * (env - held);
        env = flushDenormal(env);
        post = flushDenormal(env + postCoeff * (post - env));
        ++sampleIndex;
        return post;
    }

    double get() const noexcept { return post; }
    bool isFinite() const noexcept
    {
        return std::isfinite(env) && std::isfinite(post) && std::isfinite(holdValues[(size_t) holdHead]);
    }

private:
    double coeffForMs(double ms) const noexcept
    {
        return ms > 0.0 && sampleRate > 0.0 ? std::exp(-1000.0 / (ms * sampleRate)) : 0.0;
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

    double sampleRate = 0.0;
    double attackMs = fastAttackMs, releaseMs = fastReleaseMs, postMs = 0.0, lowCutHz = 0.0;
    double attackCoeff = 0.0, releaseCoeff = 0.0, postCoeff = 0.0;
    SvfCoeffs lowCut;
    SvfState hpf;
    double env = 0.0, post = 0.0;
    std::vector<double> holdValues { 0.0 };
    std::vector<std::uint64_t> holdIndex { 0 };
    int holdSamples = 1, holdCapacity = 1, holdHead = 0, holdCount = 0;
    std::uint64_t sampleIndex = 0;
};

class EnvelopeFilter
{
public:
    static constexpr int controlInterval = 4; // a power of two (the grid counter wraps with a mask)
    static constexpr double minCutoffHz = 30.0, maxCutoffHz = 12000.0;
    static constexpr double maxSweepOct = 5.0;
    static constexpr double maxFeedback = 3.95;      // k at Resonance 8 (k = 4 would self-oscillate)
    static constexpr double resonanceAtMaxFeedback = 8.0;
    static constexpr double maxRingSeconds = 0.15;   // longest ring time constant of the resonance
    static constexpr double sweepCeiling = 1.25;     // soft(m) saturates here: a slap opens a bit more, not 2x
    static constexpr double minDriveAtLn = 0.5;      // pre-shaper argument at LN, Saturation 0 % ...
    static constexpr double maxDriveAtLn = 1.0;      // ... and 100 % (set by the aliasing test)
    static constexpr double loopDrivePerLoopGain = 0.2; // loop shaper argument at LN / (1 + k): bounds the resonant peak
    static constexpr double smoothingSeconds = 0.02; // knobs
    static constexpr double fadeSeconds = 0.02;      // On/off and voicing crossfades
    static constexpr double evenRangeDb = 30.0;

    // Resonance 0-8 -> k 0-3.95, linear; above 8 stays at the cap in 1.0.
    static double feedbackForResonance(double resonance) noexcept
    {
        return maxFeedback * std::clamp(resonance, 0.0, resonanceAtMaxFeedback) / resonanceAtMaxFeedback;
    }

    // Largest k whose ring decays with a time constant <= maxRingSeconds at cutoff fcHz. The ladder's analog poles
    // are s = wc (-1 + k^(1/4) (1 +- j) / sqrt 2), so the decay rate is wc (1 - k^(1/4) / sqrt 2).
    static double ringCapFeedback(double fcHz) noexcept
    {
        const double x = 1.0 - 1.0 / (maxRingSeconds * 2.0 * pi * std::max(fcHz, 1.0));
        if (x <= 0.0)
            return 0.0;
        const double r = x * std::sqrt(2.0);
        return std::min(maxFeedback, r * r * r * r);
    }

    // Linear up to LN (m = 1), then saturating smoothly (matching slope) at sweepCeiling.
    static double softSweep(double m) noexcept
    {
        if (m <= 1.0)
            return std::max(0.0, m);
        const double head = sweepCeiling - 1.0;
        return 1.0 + head * std::tanh((m - 1.0) / head);
    }

    // Bounded tanh-like shaper: z (27 + z^2) / (27 + 9 z^2), flat at +-1 beyond |z| = 3 (where its slope reaches 0).
    static double shape(double z) noexcept
    {
        if (z >= 3.0)
            return 1.0;
        if (z <= -3.0)
            return -1.0;
        const double z2 = z * z;
        return z * (27.0 + z2) / (27.0 + 9.0 * z2);
    }

    static double shapeSlope(double z) noexcept
    {
        if (std::abs(z) >= 3.0)
            return 0.0;
        const double z2 = z * z, d = 27.0 + 9.0 * z2, q = 9.0 - z2;
        return 9.0 * q * q / (d * d);
    }

    // Pre-shaper argument for a signal at LN amplitude.
    static double preDrive(double saturation) noexcept
    {
        return minDriveAtLn * std::pow(maxDriveAtLn / minDriveAtLn, std::clamp(saturation, 0.0, 1.0));
    }

    // Loop shaper argument for a signal at LN amplitude, at feedback k (Saturation doesn't move it).
    static double loopDrive(double k) noexcept { return loopDrivePerLoopGain * (1.0 + k); }

    // Static makeup on the filtered signal (both shapers have unity small-signal gain): a passband peak at LN comes
    // out at its own level. The pre-shaper turns LN into r LN, r = shape(preDrive) / preDrive. In the passband the
    // loop then settles at z + k shape(z) = r loopDrive (z its shaper argument), so the feedback takes back part of
    // its compression; four Newton steps from the linear z converge from below (the left side is concave and
    // increasing for z < 3, and z < 1 here). The pre-shaper's makeup sits here, after the loop, not ahead of it: the
    // compressed note keeps the resonance from clipping harder (ahead of the loop, Resonance 10 aliased at -48 dB).
    static double makeupFor(double saturation, double k) noexcept
    {
        const double pre = preDrive(saturation), r = shape(pre) / pre;
        const double drive = r * loopDrive(k), zLinear = drive / (1.0 + k);
        double z = zLinear;
        for (int it = 0; it < 4; ++it)
            z -= (z + k * shape(z) - drive) / (1.0 + k * shapeSlope(z));
        return zLinear / shape(z) / r;
    }

    static Settings sanitise(const Settings& in, const Settings& previous) noexcept
    {
        Settings s = in;
        const auto field = [](double v, double old, double lo, double hi) {
            return std::isfinite(v) ? std::clamp(v, lo, hi) : old;
        };
        s.attackMs = field(in.attackMs, previous.attackMs, 0.3, 50.0);
        s.releaseMs = field(in.releaseMs, previous.releaseMs, 20.0, 2000.0);
        s.sweepOct = field(in.sweepOct, previous.sweepOct, 0.0, maxSweepOct);
        s.cutoffHz = field(in.cutoffHz, previous.cutoffHz, minCutoffHz, maxCutoffHz);
        s.resonance = field(in.resonance, previous.resonance, 0.0, 10.0);
        s.mix = field(in.mix, previous.mix, 0.0, 1.0);
        s.saturation = field(in.saturation, previous.saturation, 0.0, 1.0);
        s.bassKeep = field(in.bassKeep, previous.bassKeep, 0.0, 1.0);
        s.sensitivityDb = field(in.sensitivityDb, previous.sensitivityDb, -24.0, 12.0);
        s.outputDb = field(in.outputDb, previous.outputDb, -12.0, 12.0);
        if (!std::isfinite(in.detectorLowCutHz))
            s.detectorLowCutHz = previous.detectorLowCutHz;
        else
            s.detectorLowCutHz = in.detectorLowCutHz > 0.0 ? std::clamp(in.detectorLowCutHz, 20.0, 400.0) : 0.0;
        return s;
    }

    // Off-thread calibration: replays the LN snippet (as the detector hears it) through the follower once per
    // envelope speed. audioDb is the snippet's peak, right when the Comp is off; with Comp on the engine adds Comp's
    // gain at LN (Engine::envelopeCalibrationFor). Allocates (a follower); never call it on the audio thread.
    static Calibration measureCalibration(const float* detector, int numSamples, double sampleRate,
                                          double detectorLowCutHz = 0.0)
    {
        Calibration c;
        const auto peakDb = [&](Response r) {
            Follower f;
            f.prepare(sampleRate);
            f.setLowCutHz(detectorLowCutHz);
            setFollowerTimes(f, r, 0.0, 0.0);
            double peak = 0.0;
            for (int i = 0; i < numSamples; ++i)
                peak = std::max(peak, f.tick(detector[i]));
            return peak > 0.0 ? 20.0 * std::log10(peak) : Calibration::uncalibratedDb;
        };
        c.smoothDb = peakDb(Response::smooth);
        c.fastDb = peakDb(Response::fast);
        double audioPeak = 0.0;
        for (int i = 0; i < numSamples; ++i)
            audioPeak = std::max(audioPeak, (double) std::abs(detector[i]));
        c.audioDb = audioPeak > 0.0 ? 20.0 * std::log10(audioPeak) : Calibration::uncalibratedDb;
        return c;
    }

    // measureCalibration() with the low cut Off and at every grid point of CalibrationTable. Off the audio thread.
    static CalibrationTable measureCalibrationTable(const float* detector, int numSamples, double sampleRate)
    {
        CalibrationTable t;
        t.off = measureCalibration(detector, numSamples, sampleRate, 0.0);
        for (int k = 0; k < CalibrationTable::numLowCuts; ++k)
        {
            const auto c = measureCalibration(detector, numSamples, sampleRate, CalibrationTable::lowCutHzAt(k));
            t.smoothDb[(size_t) k] = c.smoothDb;
            t.fastDb[(size_t) k] = c.fastDb;
        }
        return t;
    }

    void prepare(double sampleRateToUse, int /*maxBlockSize*/)
    {
        sampleRate = sampleRateToUse;
        follower.prepare(sampleRate);
        const double tickRate = sampleRate / controlInterval;
        for (auto* s : { &log2Cutoff, &sweep, &feedback, &mix, &saturation, &bassKeep, &sensitivityDb, &outputDb })
            s->prepare(tickRate, smoothingSeconds, 1.0e-9);
        fadeStep = controlInterval / (fadeSeconds * sampleRate);
        reset();
    }

    // Clears the signal state and restarts the control grid; settings jump to their targets.
    void reset() noexcept
    {
        for (auto* s : { &log2Cutoff, &sweep, &feedback, &mix, &saturation, &bassKeep, &sensitivityDb, &outputDb })
            s->snapToTarget();
        active = requested;
        setFollowerTimes(follower, active.response, active.attackMs, active.releaseMs);
        follower.setLowCutHz(active.detectorLowCutHz);
        enableGain = enableTarget ? 1.0 : 0.0;
        tapGain = tapGoal(active);
        clearSignalState();
        tickPhase = 0;
        controlTick();
        cur = tgt; // no ramp after a reset
        std::fill(step.begin(), step.end(), 0.0);
        tickPhase = 0;
        publishMeters();
    }

    void setSettings(const Settings& s) noexcept
    {
        requested = sanitise(s, requested);
        log2Cutoff.setTarget(std::log2(requested.cutoffHz));
        sweep.setTarget(requested.sweepOct);
        feedback.setTarget(feedbackForResonance(requested.resonance));
        mix.setTarget(requested.mix);
        saturation.setTarget(requested.saturation);
        bassKeep.setTarget(requested.bassKeep);
        sensitivityDb.setTarget(requested.sensitivityDb);
        outputDb.setTarget(requested.outputDb);
    }

    const Settings& getSettings() const noexcept { return requested; }

    void setCalibration(const Calibration& c) noexcept
    {
        if (std::isfinite(c.smoothDb))
            calibration.smoothDb = std::clamp(c.smoothDb, -80.0, 12.0);
        if (std::isfinite(c.fastDb))
            calibration.fastDb = std::clamp(c.fastDb, -80.0, 12.0);
        if (std::isfinite(c.audioDb))
            calibration.audioDb = std::clamp(c.audioDb, -80.0, 12.0);
    }

    const Calibration& getCalibration() const noexcept { return calibration; }

    // On/off with a 20 ms crossfade; the filter and detector keep running while off, so engaging never grabs.
    void setEnabled(bool on) noexcept { enableTarget = on; }
    // Off and fully faded out (audio thread): the next process() call returns its input unchanged, so the owner may run
    // it on a copy to keep it warm and leave the signal untouched (bit-identical to no filter).
    bool isFullyOff() const noexcept
    {
        return !enableTarget && enableGain == 0.0 && cur[rEnable] == 0.0 && tgt[rEnable] == 0.0;
    }

    // detector: the signal the follower listens to (the pre-comp tap); nullptr listens to io itself.
    void process(float* io, const float* detector, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (tickPhase == 0)
                controlTick();
            tickPhase = (tickPhase + 1) & (controlInterval - 1);
            for (size_t r = 0; r < numRamps; ++r)
                cur[r] += step[r];

            const double x = io[i];
            follower.tick(detector != nullptr ? detector[i] : x);

            const double g = cur[rG], k = cur[rK], a = cur[rDrive], ap = cur[rPreDrive];
            const double G = g / (1.0 + g), H = 1.0 - G;
            const double G2 = G * G, G4 = G2 * G2;
            const double S = H * (G2 * G * s1 + G2 * s2 + G * s3 + s4);
            const double w = shape(ap * x) / ap - k * S; // Saturation's pre-shaper, unity small-signal gain
            const double kG4 = k * G4;

            // Loop input u = T(w - k G^4 u), T(v) = shape(a v) / a: two Newton steps from the linear solution, then
            // one evaluation of T, so |u| <= 1/a whatever the input.
            double u = w / (1.0 + kG4);
            for (int it = 0; it < 2; ++it)
            {
                const double z = a * (w - kG4 * u);
                u -= (u - shape(z) / a) / (1.0 + kG4 * shapeSlope(z));
            }
            u = shape(a * (w - kG4 * u)) / a;

            const double v1 = (u - s1) * G, y1 = v1 + s1;
            s1 = y1 + v1;
            const double v2 = (y1 - s2) * G, y2 = v2 + s2;
            s2 = y2 + v2;
            const double v3 = (y2 - s3) * G, y3 = v3 + s3;
            s3 = y3 + v3;
            const double v4 = (y3 - s4) * G, y4 = v4 + s4;
            s4 = y4 + v4;
            if (std::abs(s1) + std::abs(s2) + std::abs(s3) + std::abs(s4) < denormalThreshold)
                s1 = s2 = s3 = s4 = 0.0;

            const double tap = cur[rCin] * (cur[rLp4] * y4 + cur[rLp2] * y2) + cur[rBp] * 2.0 * (y1 - y2);
            const double y = cur[rDry] * x + cur[rWet] * tap;
            io[i] = (float) (x + cur[rEnable] * (y - x));
        }
        publishMeters();
    }

    void process(float* io, int numSamples) noexcept { process(io, nullptr, numSamples); }

    int latencySamples() const noexcept { return 0; }

    // True once after the state went non-finite (NaN/Inf input) and was reset.
    bool consumeNonFiniteReset() noexcept
    {
        const bool was = nonFiniteReset;
        nonFiniteReset = false;
        return was;
    }

    // Meters, safe from any thread: the cutoff at the last control tick and the follower's output after the last
    // sample, as of the end of the last process() call (or reset()).
    double getCutoffHz() const noexcept { return cutoffMeter.load(std::memory_order_relaxed); }
    double getEnvelope() const noexcept { return envelopeMeter.load(std::memory_order_relaxed); }

    // Test hooks (audio thread only): targets at the last control tick.
    double getEffectiveFeedback() const noexcept { return tgt[rK]; }
    double getBassKeepGain() const noexcept { return tgt[rCin]; } // on the low-pass taps
    double getWetGain() const noexcept { return tgt[rWet]; } // = the wet path's small-signal gain
    bool signalStateIsZero() const noexcept
    {
        return s1 == 0.0 && s2 == 0.0 && s3 == 0.0 && s4 == 0.0 && follower.get() == 0.0;
    }

private:
    enum RampIndex : size_t
    {
        rG,
        rK,
        rCin,
        rDrive,
        rPreDrive,
        rLp4,
        rLp2,
        rBp,
        rWet,
        rDry,
        rEnable,
        numRamps
    };

    static std::array<double, 3> tapGoal(const Settings& s) noexcept
    {
        if (s.voicing == Voicing::bandPass)
            return { 0.0, 0.0, 1.0 };
        return s.slope == Slope::deep ? std::array<double, 3> { 1.0, 0.0, 0.0 } : std::array<double, 3> { 0.0, 1.0, 0.0 };
    }

    static void setFollowerTimes(Follower& f, Response r, double attackMs, double releaseMs) noexcept
    {
        if (r == Response::smooth)
            f.setTimes(Follower::smoothAttackMs, Follower::smoothReleaseMs, Follower::smoothPostMs);
        else if (r == Response::fast)
            f.setTimes(Follower::fastAttackMs, Follower::fastReleaseMs, 0.0);
        else
            f.setTimes(attackMs, releaseMs, 0.0);
    }

    // E_LN in follower units for the active response. Manual times use the speed whose attack is nearer (log scale).
    double loudestNoteAmplitude() const noexcept
    {
        const bool fast = active.response == Response::fast
                          || (active.response == Response::manual
                              && active.attackMs < std::sqrt(Follower::fastAttackMs * Follower::smoothAttackMs));
        return std::pow(10.0, (fast ? calibration.fastDb : calibration.smoothDb) / 20.0);
    }

    void publishMeters() noexcept
    {
        cutoffMeter.store(tickCutoffHz, std::memory_order_relaxed);
        envelopeMeter.store(follower.get(), std::memory_order_relaxed);
    }

    void clearSignalState() noexcept
    {
        s1 = s2 = s3 = s4 = 0.0;
        follower.reset();
    }

    void controlTick() noexcept
    {
        if (!(std::isfinite(s1) && std::isfinite(s2) && std::isfinite(s3) && std::isfinite(s4) && follower.isFinite()))
        {
            clearSignalState();
            nonFiniteReset = true;
        }

        if (active.response != requested.response || active.attackMs != requested.attackMs
            || active.releaseMs != requested.releaseMs)
            setFollowerTimes(follower, requested.response, requested.attackMs, requested.releaseMs);
        if (active.detectorLowCutHz != requested.detectorLowCutHz)
            follower.setLowCutHz(requested.detectorLowCutHz);
        active = requested;

        const double cutoffLog2 = log2Cutoff.next(), sweepOct = sweep.next(), kRequested = feedback.next();
        const double mixNow = mix.next(), satNow = saturation.next(), keep = bassKeep.next();
        const double sens = sensitivityDb.next(), outGain = std::pow(10.0, outputDb.next() / 20.0);

        // Envelope -> cutoff (16 §4).
        double m = follower.get() / loudestNoteAmplitude() * std::pow(10.0, -sens / 20.0);
        if (active.curve == Curve::even)
            m = m > 0.0 ? std::max(0.0, 1.0 + 20.0 * std::log10(m) / evenRangeDb) : 0.0;
        const double octaves = (active.direction == Direction::up ? 1.0 : -1.0) * sweepOct * softSweep(m);
        const double topHz = std::min(maxCutoffHz, 0.25 * sampleRate); // g <= 1 keeps every stage non-ringing
        tickCutoffHz = std::clamp(std::exp2(cutoffLog2 + octaves), minCutoffHz, topHz);

        // Voicing and On/off fades.
        const auto goal = tapGoal(active);
        for (size_t t = 0; t < 3; ++t)
            tapGain[t] = tapGain[t] < goal[t] ? std::min(goal[t], tapGain[t] + fadeStep)
                                              : std::max(goal[t], tapGain[t] - fadeStep);
        const double enableGoal = enableTarget ? 1.0 : 0.0;
        enableGain = enableGain < enableGoal ? std::min(enableGoal, enableGain + fadeStep)
                                             : std::max(enableGoal, enableGain - fadeStep);

        const double k = std::min(kRequested, ringCapFeedback(tickCutoffHz));
        const double lnAudio = std::pow(10.0, calibration.audioDb / 20.0);

        cur = tgt; // re-anchor exactly on the previous grid point
        tgt[rG] = prewarp(tickCutoffHz, sampleRate);
        tgt[rK] = k;
        tgt[rCin] = 1.0 + keep * k;
        tgt[rDrive] = loopDrive(k) / lnAudio;
        tgt[rPreDrive] = preDrive(satNow) / lnAudio;
        tgt[rLp4] = tapGain[0];
        tgt[rLp2] = tapGain[1];
        tgt[rBp] = tapGain[2];
        tgt[rWet] = mixNow * makeupFor(satNow, k) * outGain;
        tgt[rDry] = (1.0 - mixNow) * outGain;
        tgt[rEnable] = enableGain;
        for (size_t r = 0; r < numRamps; ++r)
            step[r] = (tgt[r] - cur[r]) / controlInterval;
    }

    double sampleRate = 48000.0;
    Settings requested, active;
    Calibration calibration;
    bool enableTarget = true, nonFiniteReset = false;

    Smoother log2Cutoff { std::log2(Settings {}.cutoffHz) }, sweep { Settings {}.sweepOct },
        feedback { feedbackForResonance(Settings {}.resonance) }, mix { Settings {}.mix },
        saturation { Settings {}.saturation }, bassKeep { Settings {}.bassKeep }, sensitivityDb { 0.0 },
        outputDb { 0.0 };
    std::array<double, 3> tapGain { 0.0, 0.0, 1.0 };
    double enableGain = 1.0, fadeStep = 1.0, tickCutoffHz = Settings {}.cutoffHz;
    std::array<double, numRamps> cur {}, tgt {}, step {};
    int tickPhase = 0;

    Follower follower;
    double s1 = 0.0, s2 = 0.0, s3 = 0.0, s4 = 0.0;

    static_assert(std::atomic<double>::is_always_lock_free, "the meters must be lock-free");
    std::atomic<double> cutoffMeter { Settings {}.cutoffHz }, envelopeMeter { 0.0 };
};
} // namespace umbriel::dsp::envf
