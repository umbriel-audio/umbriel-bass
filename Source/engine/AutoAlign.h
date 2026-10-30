// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <juce_core/juce_core.h>

#include "../analysis/Alignment.h"
#include "../dsp/Alignment.h"

class NamModel;

// Auto-align (N13; 14 §5, 15 §4.3): the phase correction that makes the clean and amp bands sum without a notch.
//
// Off the audio thread, a worker probes a shadow instance of the capture (plus the cab when it sits on the high band),
// built exactly per the amp-path contract in analysis/Alignment.h, and fits a grid of 10 Splits x both slopes plus
// Blend (analysis::align()). The result becomes a Table, a fixed-size, trivially copyable snapshot that reaches the
// audio thread through a lock-free triple buffer. The audio thread picks the correction for the current Split and
// slope (interpolating between the two grid fits around it when they share a structure, else taking the nearer one),
// applies the manual overrides (Polarity, Phase rotate, Fine delay) and hands it to the Stage in the split path:
// polarity on the amp band, an allpass on the band the fit chose, the fine delay on the clean band. Nothing adds
// latency: the only delay is on the clean band, within 0-2 ms.
//
// Everything in this header above Worker is real-time safe (no allocation, no locks, no exceptions).
namespace engine::autoalign
{
using Correction = umbriel::analysis::Correction;
using AllpassType = umbriel::analysis::AllpassType;
using FitStatus = umbriel::analysis::Status;

inline constexpr int gridSize = 10;
// A change of correction structure (polarity, allpass type or side) crossfades between two chains (14 §5: 50 ms).
inline constexpr double structureFadeSeconds = 0.05;
// A larger allpass-corner step within one structure crossfades instead of gliding (Stage::setTarget()).
inline constexpr double maxGlideOctaves = 2.0;
inline constexpr double maxDelayMs = umbriel::dsp::FractionalDelay::maxDelayMs;

// The fitted corrections, as the audio thread uses them. valid == false: no fit (play neutral, no correction).
struct Table
{
    bool valid = false;
    bool measured = false; // false: a failure fallback (best broadband polarity + delay, or nothing)
    std::array<double, gridSize> gridHz {};
    std::array<Correction, 2 * gridSize> split {}; // [2 i + (lr4 ? 1 : 0)], as analysis::Result::splitFits
    std::array<FitStatus, 2 * gridSize> splitStatus {};
    std::array<double, 2 * gridSize> splitNotchDb {}; // infinity when not predicted
    Correction blend;
    FitStatus blendStatus = FitStatus::check;
    double blendNotchDb = 0.0;

    bool operator==(const Table&) const = default;
};

// The manual Phase controls (parameters alignPolarity, alignRotate(Auto), alignDelay(Auto)).
struct Manual
{
    int polarity = 0; // 0 Auto, 1 Normal, 2 Inverted
    bool rotateAuto = true;
    float rotateDeg = 0.0f; // the amp band's phase lag behind the clean band at Split, 0..360
    bool delayAuto = true;
    float delayMs = 0.0f; // the clean band's fine delay, 0..2 ms

    bool any() const noexcept { return polarity != 0 || !rotateAuto || !delayAuto; }
    bool operator==(const Manual&) const = default;
};

struct Selection
{
    Correction correction;
    FitStatus status = FitStatus::check;
    double notchDb = std::numeric_limits<double>::infinity();
};

// Where Phase rotate is measured in Blend mode: the centre of the Blend fit's band.
inline double blendRotationHz() noexcept
{
    const umbriel::analysis::FitSettings defaults;
    return std::sqrt(defaults.blendLowHz * defaults.blendHighHz);
}

inline double rotationHz(double splitHz, bool blendMode) noexcept
{
    return blendMode ? blendRotationHz() : (std::isfinite(splitHz) ? splitHz : 150.0);
}

// The fitted correction for a Split, slope and mode. Between two grid fits of one structure it interpolates (delay
// linearly, allpass corner and Q in log), so dragging Split glides; where neighbours differ in structure it takes the
// nearer one, and the Stage crossfades at the switch.
inline Selection select(const Table& t, double splitHz, bool lr4, bool blendMode) noexcept
{
    if (!t.valid)
        return {};
    if (blendMode)
        return { t.blend, t.blendStatus, t.blendNotchDb };
    const size_t s = lr4 ? 1 : 0;
    const double f = std::clamp(std::isfinite(splitHz) ? splitHz : 150.0, t.gridHz.front(), t.gridHz.back());
    size_t i = 0;
    while (i + 2 < (size_t) gridSize && f > t.gridHz[i + 1])
        ++i;
    const double span = std::log(t.gridHz[i + 1] / t.gridHz[i]);
    const double x = span > 0.0 ? std::clamp(std::log(f / t.gridHz[i]) / span, 0.0, 1.0) : 0.0;
    const size_t a = 2 * i + s, b = 2 * (i + 1) + s;
    const size_t nearer = x < 0.5 ? a : b;
    Selection out { t.split[nearer], t.splitStatus[nearer], t.splitNotchDb[nearer] };
    const auto& ca = t.split[a];
    const auto& cb = t.split[b];
    if (ca.sameStructure(cb))
    {
        auto& c = out.correction;
        c = ca;
        c.cleanDelayMs = ca.cleanDelayMs + x * (cb.cleanDelayMs - ca.cleanDelayMs);
        if (c.allpass != AllpassType::none && ca.allpassHz > 0.0 && cb.allpassHz > 0.0)
            c.allpassHz = std::exp(std::log(ca.allpassHz) + x * (std::log(cb.allpassHz) - std::log(ca.allpassHz)));
        if (c.allpass == AllpassType::secondOrder && ca.allpassQ > 0.0 && cb.allpassQ > 0.0)
            c.allpassQ = std::exp(std::log(ca.allpassQ) + x * (std::log(cb.allpassQ) - std::log(ca.allpassQ)));
    }
    return out;
}

// The phase lag, in degrees (0..360), that a correction's allpass puts on the amp band relative to the clean band at
// hz: what the Phase rotate control shows. An allpass on the clean band lags the clean band, i.e. leads the amp band.
inline double rotationDegrees(const Correction& c, double hz, double sampleRate) noexcept
{
    using umbriel::dsp::pi;
    if (c.allpass == AllpassType::none || !(c.allpassHz > 0.0) || !(sampleRate > 0.0))
        return 0.0;
    const double w = umbriel::dsp::prewarp(hz, sampleRate) / umbriel::dsp::prewarp(c.allpassHz, sampleRate);
    double lag = 0.0;
    if (c.allpass == AllpassType::firstOrder)
        lag = 2.0 * std::atan(w);
    else
        lag = 2.0 * std::atan2(w / std::max(0.05, c.allpassQ), 1.0 - w * w);
    double degrees = lag * 180.0 / pi + (c.allpassInvert ? 180.0 : 0.0);
    degrees = c.allpassOnAmp ? degrees : 360.0 - degrees;
    degrees = std::fmod(degrees, 360.0);
    return degrees < 0.0 ? degrees + 360.0 : degrees;
}

// Phase rotate in Manual: the allpass that lags the amp band by `degrees` behind the clean band at hz. The fitted
// allpass keeps its order and side (no allpass: the amp band), so seeding Manual from rotationDegrees() of the auto
// correction reproduces it exactly (Phase rotate doesn't jump when it's touched), and each family is continuous over
// the whole turn, so a drag or automation never changes the structure mid-turn:
//   2nd order: only the corner moves (Q kept); its lag runs 0..360 degrees on its own.
//   1st order: lag 0..180 on its band, then that band also inverted with lag 0..180 again. Where the two halves meet,
//   the allpass is at a corner extreme and the band is about -1 (or +1) on both sides of the switch, so the structure
//   crossfade there sums two near-identical chains (never two opposite ones, which would null mid-fade).
// 0 (or 360): no allpass, which the extremes of both families approach.
inline Correction withRotation(Correction c, double degrees, double hz, double sampleRate) noexcept
{
    using umbriel::dsp::pi;
    double r = std::isfinite(degrees) ? std::fmod(degrees, 360.0) : 0.0;
    if (r < 0.0)
        r += 360.0;
    if (r < 0.01 || r > 359.99 || !(sampleRate > 0.0))
    {
        c.allpass = AllpassType::none;
        c.allpassOnAmp = c.allpassInvert = false;
        c.allpassHz = c.allpassQ = 0.0;
        return c;
    }
    double w = 1.0; // the frequency, relative to the (prewarped) corner, where the lag is reached
    if (c.allpass == AllpassType::secondOrder && c.allpassQ > 0.0)
    {
        // lag = 2 atan2(k w, 1 - w^2), k = 1/Q: tan(lag / 2) (1 - w^2) = k w.
        c.allpassInvert = false;
        const double lag = (c.allpassOnAmp ? r : 360.0 - r) * pi / 180.0;
        const double k = 1.0 / std::max(0.05, c.allpassQ);
        const double t = std::tan(0.5 * lag);
        if (std::abs(lag - pi) > 1.0e-9 && std::isfinite(t))
            w = t > 0.0 ? (-k + std::sqrt(k * k + 4.0 * t * t)) / (2.0 * t)
                        : (-k - std::sqrt(k * k + 4.0 * t * t)) / (2.0 * t);
    }
    else
    {
        c.allpassOnAmp = c.allpass == AllpassType::firstOrder ? c.allpassOnAmp : true;
        c.allpass = AllpassType::firstOrder;
        c.allpassQ = 0.0;
        double sideLag = c.allpassOnAmp ? r : 360.0 - r; // 0..360 on the allpass's band
        c.allpassInvert = sideLag > 180.0;
        if (c.allpassInvert)
            sideLag -= 180.0;
        const double lag = std::clamp(sideLag * pi / 180.0, 1.0e-9, pi - 1.0e-4);
        w = std::tan(0.5 * lag);
    }
    const double g = umbriel::dsp::prewarp(hz, sampleRate) / std::max(w, 1.0e-9);
    c.allpassHz = umbriel::dsp::clampCutoff(std::atan(g) * sampleRate / pi, sampleRate);
    return c;
}

// The correction that plays: the fitted one with each manual control laid over it.
inline Correction applyManual(const Correction& fitted, const Manual& m, double hz, double sampleRate) noexcept
{
    Correction c = fitted;
    if (m.polarity == 1)
        c.invertAmp = false;
    else if (m.polarity == 2)
        c.invertAmp = true;
    if (!m.delayAuto)
        c.cleanDelayMs = std::clamp(std::isfinite(m.delayMs) ? (double) m.delayMs : 0.0, 0.0, maxDelayMs);
    if (!m.rotateAuto)
        c = withRotation(c, m.rotateDeg, hz, sampleRate);
    return c;
}

// Single-writer, single-reader handover without locks or allocation: the writer fills its back buffer and swaps it
// into the middle; the reader swaps the middle out when it is newer. The newest value always wins.
template <typename T>
class TripleBuffer
{
public:
    // One writer at a time (callers serialise writers; the swap orders the data).
    void write(const T& value) noexcept
    {
        buffers[(size_t) back] = value;
        back = middle.exchange(back | fresh, std::memory_order_acq_rel) & indexMask;
    }

    // The reader: the newest value written since the last call, or null.
    const T* takeNewest() noexcept
    {
        if ((middle.load(std::memory_order_acquire) & fresh) == 0)
            return nullptr;
        front = middle.exchange(front, std::memory_order_acq_rel) & indexMask;
        return &buffers[(size_t) front];
    }

private:
    static constexpr int fresh = 4, indexMask = 3;
    std::array<T, 3> buffers {};
    std::atomic<int> middle { 1 };
    int back = 0, front = 2;
};

// The correction blocks in the split path. Two chains (fine delay on the clean band, polarity on the amp band, an
// allpass on either) always run, so a chain is warm when it's faded in. Within one structure the active chain glides
// (the blocks' own per-sample smoothing, 15 ms); a change of structure snaps the other chain to the new correction and
// crossfades to it over structureFadeSeconds. A further change during a fade waits for it to end. Zero latency.
class Stage
{
public:
    void prepare(double rate, int maxBlockSize, const Correction& initial)
    {
        sampleRate = rate;
        for (auto& chain : chains)
            chain.prepare(rate, maxBlockSize);
        for (auto* buffer : { &clean0, &amp0, &clean1, &amp1 })
            buffer->assign((size_t) std::max(1, maxBlockSize), 0.0f);
        fadeLength = std::max(1, (int) std::lround(structureFadeSeconds * rate));
        chains[0].snap(initial);
        chains[1].snap(initial);
        active = 0;
        fading = false;
        fadePosition = 0;
        target = initial;
    }

    void reset() noexcept
    {
        for (auto& chain : chains)
            chain.reset();
    }

    // Audio thread, once per block.
    void setTarget(const Correction& c) noexcept
    {
        target = c;
        auto& current = chains[(size_t) active];
        // A corner jump of more than maxGlideOctaves (Phase rotate wrapping past 0/360 on a 2nd-order allpass) crossfades
        // too: gliding an allpass corner across the band that fast modulates the level.
        const bool cornerJump = c.allpass != AllpassType::none && c.allpass == current.structure.allpass
                                && c.allpassHz > 0.0 && current.structure.allpassHz > 0.0
                                && std::abs(std::log2(c.allpassHz / current.structure.allpassHz)) > maxGlideOctaves;
        if (c.sameStructure(current.structure) && !cornerJump)
        {
            current.glide(c);
            return;
        }
        if (fading)
            return; // taken up when this fade ends (setTarget runs every block)
        active = 1 - active;
        chains[(size_t) active].snap(c);
        fading = true;
        fadePosition = 0;
    }

    const Correction& getTarget() const noexcept { return target; }
    bool isFading() const noexcept { return fading; }

    // The last amp-band output (sanity of the amp-side states, see SplitPath::isPostCaptureSane()).
    float getLastAmpOut() const noexcept { return lastAmp; }

    void process(float* clean, float* amp, int numSamples) noexcept
    {
        if (numSamples <= 0)
            return;
        const auto n = (size_t) numSamples;
        std::copy(clean, clean + n, clean0.begin());
        std::copy(amp, amp + n, amp0.begin());
        std::copy(clean, clean + n, clean1.begin());
        std::copy(amp, amp + n, amp1.begin());
        chains[0].process(clean0.data(), amp0.data(), numSamples);
        chains[1].process(clean1.data(), amp1.data(), numSamples);
        const auto& inC = active == 0 ? clean0 : clean1;
        const auto& inA = active == 0 ? amp0 : amp1;
        const auto& outC = active == 0 ? clean1 : clean0;
        const auto& outA = active == 0 ? amp1 : amp0;
        if (!fading)
        {
            std::copy(inC.begin(), inC.begin() + (std::ptrdiff_t) n, clean);
            std::copy(inA.begin(), inA.begin() + (std::ptrdiff_t) n, amp);
        }
        else
        {
            for (size_t i = 0; i < n; ++i)
            {
                const float w = std::min(1.0f, (float) (fadePosition + (int) i + 1) / (float) fadeLength);
                clean[i] = outC[i] + w * (inC[i] - outC[i]);
                amp[i] = outA[i] + w * (inA[i] - outA[i]);
            }
            fadePosition += numSamples;
            if (fadePosition >= fadeLength)
                fading = false;
        }
        lastAmp = amp[n - 1];
    }

private:
    struct Chain
    {
        umbriel::dsp::FractionalDelay delay;
        umbriel::dsp::Allpass1 ap1;
        umbriel::dsp::Allpass2 ap2;
        Correction structure;

        void prepare(double rate, int maxBlockSize)
        {
            delay.prepare(rate, maxBlockSize);
            ap1.prepare(rate, maxBlockSize);
            ap2.prepare(rate, maxBlockSize);
        }

        void reset() noexcept
        {
            delay.reset();
            ap1.reset();
            ap2.reset();
        }

        void glide(const Correction& c) noexcept
        {
            delay.setDelayMs(std::clamp(c.cleanDelayMs, 0.0, maxDelayMs));
            if (c.allpass == AllpassType::firstOrder)
                ap1.setCornerHz(c.allpassHz);
            else if (c.allpass == AllpassType::secondOrder)
            {
                ap2.setCornerHz(c.allpassHz);
                ap2.setQ(c.allpassQ);
            }
            structure = c;
        }

        // Jumps to c (the chain is silent in the mix while it's snapped). The allpasses start from rest, so the
        // state doesn't depend on what the chain played long ago.
        void snap(const Correction& c) noexcept
        {
            glide(c);
            delay.setDelayMsImmediate(std::clamp(c.cleanDelayMs, 0.0, maxDelayMs));
            ap1.snapToTarget();
            ap2.snapToTarget();
            ap1.reset();
            ap2.reset();
        }

        void process(float* clean, float* amp, int numSamples) noexcept
        {
            delay.process(clean, numSamples);
            float* side = structure.allpassOnAmp ? amp : clean;
            if (structure.allpass == AllpassType::firstOrder)
                ap1.process(side, numSamples);
            else if (structure.allpass == AllpassType::secondOrder)
                ap2.process(side, numSamples);
            if (structure.allpass != AllpassType::none && structure.allpassInvert)
                for (int i = 0; i < numSamples; ++i)
                    side[i] = -side[i];
            if (structure.invertAmp)
                for (int i = 0; i < numSamples; ++i)
                    amp[i] = -amp[i];
        }
    };

    double sampleRate = 48000.0;
    std::array<Chain, 2> chains;
    std::vector<float> clean0, amp0, clean1, amp1;
    int active = 0, fadeLength = 1, fadePosition = 0;
    bool fading = false;
    Correction target;
    float lastAmp = 0.0f;
};

// ---- Off the audio thread (allocates) -----------------------------------------------------------------------------

// A Table from a fit (sanitised: finite delays within range, valid allpass corners).
Table tableFrom(const umbriel::analysis::Result& result);
// A Table that says "couldn't measure" (valid, not measured, neutral corrections, status Check everywhere).
Table failedTable();

// The session's stored form: exact (doubles as bit patterns), versioned, and checked on the way back in.
juce::String serialise(const Table& table);
std::optional<Table> deserialise(const juce::String& text);

// What a session stores: the table and what it was fitted for. A restore plays it only when the same capture (and
// the same high-band cab, if the fit included one) loaded and the settings the fit depends on still match; otherwise
// it measures (a fit is never applied to a capture it wasn't made for).
struct StoredFit
{
    Table table;
    juce::String captureSha; // SHA-256 of the capture fitted
    juce::String cabSha;     // SHA-256 of the cab the probe included (on the high band); empty: none
    float driveDb = 0.0f, gruntDb = 0.0f, attackDb = 0.0f;
    bool cabInPath = false, cabWholeRig = false;
    double probeLevelDb = -12.0;

    bool operator==(const StoredFit&) const = default;
};
juce::String serialise(const StoredFit& stored);
std::optional<StoredFit> deserialiseStored(const juce::String& text);

// What a fit depends on besides the capture (the processor re-fits when part of it changes; 14 §5).
struct FitInputs
{
    float driveDb = 0.0f, gruntDb = 0.0f, attackDb = 0.0f;
    float overlapOct = 0.0f;
    bool fizzAuto = true;
    float fizzHz = 5500.0f;
    bool cabInPath = false;   // an enabled cab holds an IR or model (Fizz Auto follows it)
    bool cabOnHighBand = false; // ... and sits on the amp band (High band): then it's part of the amp path
    double probeLevelDb = -12.0; // the calibrated playing level at the split input
    double ampGain = 1.0;        // the amp band's level relative to the clean band after the path (the level match)
};

// The amp path exactly per the contract in analysis/Alignment.h: Grunt and Attack shelves, Drive, the capture, its DC
// block, Fizz (as the split path would set it), the cab when it sits on the high band, Drive compensation. Throws
// std::runtime_error("cancelled") when `cancel` is raised, so a probe stops within one block. Uses (and resets) the
// shadow instances; they must be prepared at sampleRate for blocks of up to maxBlockSize.
umbriel::analysis::AmpPath makeAmpPath(NamModel& capture, NamModel* cab, const FitInputs& inputs, double sampleRate,
                                       int maxBlockSize, const std::atomic<bool>* cancel);

// Runs fits on its own thread, newest request wins: a request made while one runs cancels it. Shadows are loaded on
// the worker (from the file, or taken from a provided instance) and cached per capture/cab key, so the message thread
// never parses a model for a fit. Results go to `deliver` on the worker thread with the request's generation.
class Worker
{
public:
    struct Source
    {
        int key = 0; // identifies the installed capture/cab; a new key loads a new shadow
        juce::File file;
        std::shared_ptr<NamModel> provided; // a test shadow, used instead of the file (unprepared)
        double slimmableSize = 1.0;         // A2 Full (1) / Lite (0); ignored by other models
    };
    struct Job
    {
        int generation = 0;
        Source capture;
        std::optional<Source> cab; // only when the cab sits on the high band
        FitInputs inputs;
        double sampleRate = 48000.0;
        double timeoutSeconds = 5.0;
        double fitTimeoutSeconds = std::numeric_limits<double>::infinity(); // the grid's own budget (tests)
    };
    using Deliver = std::function<void(const Table&, int generation, const juce::String& reason)>;

    static constexpr int probeBlockSize = 512;

    explicit Worker(Deliver deliverToUse);
    ~Worker();
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    void request(Job job);
    // Drops the pending request and cancels the running one (returns at once; nothing is delivered for them).
    void cancel();
    bool waitUntilIdle(int timeoutMs);
    bool isBusy();
    // Probes started since construction (a fit that measures the path counts once).
    int getProbeCount() const noexcept { return probes.load(); }

private:
    void run();

    Deliver deliver;
    std::mutex mutex;
    std::condition_variable wake, idle;
    std::optional<Job> pending;
    bool running = false, quit = false;
    std::atomic<bool> cancelRunning { false };
    std::atomic<int> probes { 0 };
    std::thread thread;
};
} // namespace engine::autoalign
