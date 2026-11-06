// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// The envelope filter's 16 §7 tests that were deferred at N33W: no clicks against a per-sample-exact reference (Sound,
// On and Cutoff automation changes at Fast, Sweep 5, k = 3.9), string evenness (the same relative pluck on B0..G2),
// Split common-mode (the filter sits before the split, so the sum stays coherent across Split settings) and the shipped
// VST3 playing the filter. Categories: "EnvelopeFilter" (block), "Wiring" (processor), "Shipped" (hosted binary).
// Auto level isn't built yet, so its test waits with it (docs/features/envelope-filter.md).

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <iterator>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "TestDsp.h"
#include "TestSignals.h"
#include "dsp/EnvelopeFilter.h"
#include "state/ParamIds.h"

namespace
{
namespace envf = umbriel::dsp::envf;
namespace ids = umbriel::params;
using envf::EnvelopeFilter;
using Slot = UmbrielProcessor::Slot;

constexpr double fs = 48000.0;
constexpr double pi = 3.14159265358979323846;

double toDb(double g)
{
    return 20.0 * std::log10(std::max(g, 1.0e-30));
}

double resonanceForFeedback(double k)
{
    return k / EnvelopeFilter::maxFeedback * EnvelopeFilter::resonanceAtMaxFeedback;
}

// Plucks on B0, E1, A1, D2 and G2, a quarter second apart, each with six harmonics, a 1 ms rise and a 0.3 s decay,
// at the given peak, plus a little noise: a stand-in for a DI phrase with fast attacks.
std::vector<float> diPhrase(double peak, double seconds)
{
    const size_t total = (size_t) (seconds * fs), noteLength = (size_t) (0.25 * fs);
    const double notes[] = { 30.87, 41.2, 55.0, 73.42, 98.0 };
    std::vector<float> y(total, 0.0f);
    for (size_t start = 0, k = 0; start < total; start += noteLength, ++k)
    {
        const double f0 = notes[k % 5];
        for (size_t i = 0; i < noteLength && start + i < total; ++i)
        {
            const double t = (double) i / fs;
            double v = 0.0;
            for (int h = 1; h <= 6; ++h)
                v += std::sin(2.0 * pi * h * f0 * t + 0.4 * h) / h;
            y[start + i] = (float) (peak / 1.8 * v * (1.0 - std::exp(-t / 0.001)) * std::exp(-t / 0.3));
        }
    }
    std::uint32_t seed = 11;
    for (auto& v : y)
    {
        seed = seed * 1664525u + 1013904223u;
        v += (float) (1.0e-3 * ((double) seed / 4294967296.0 * 2.0 - 1.0));
    }
    return y;
}

// The same ladder and mapping as EnvelopeFilter, with the control evaluated exactly at every sample instead of on the
// control grid with linear ramps between grid points. It runs on the grid's own control timeline, so the comparison
// isolates what the grid adds: the cutoff follows the envelope as of controlInterval - 1 samples back (the documented
// one-grid-step control lag; the test checks this alignment is the best one), the knobs glide on per-sample one-poles with the same 20 ms time constant (equal to the grid's at every
// grid point), and the On and voicing fades step per sample. Discrete settings that change at a grid point (Response,
// the low cut) switch on the same sample in both. Direction and Curve changes are left out: the grid ramps those over
// one step, which an exact reference has no exact equivalent for (and Sound changes don't touch them).
class ExactEnvelopeFilter
{
public:
    void prepare(const envf::Settings& s, bool enabled)
    {
        follower.prepare(fs);
        for (auto* sm : smoothers())
            sm->prepare(fs, EnvelopeFilter::smoothingSeconds, 1.0e-9);
        set(s, enabled);
        for (auto* sm : smoothers())
            sm->snapToTarget();
        applyActive();
        enableGain = enabled ? 1.0 : 0.0;
        tapGain = tapGoal(active);
        history.fill(0.0);
        historyIndex = 0;
        s1 = s2 = s3 = s4 = 0.0;
    }

    // Call only at grid points (the test's 64-sample blocks are).
    void set(const envf::Settings& s, bool enabled)
    {
        requested = EnvelopeFilter::sanitise(s, requested);
        log2Cutoff.setTarget(std::log2(requested.cutoffHz));
        sweep.setTarget(requested.sweepOct);
        feedback.setTarget(EnvelopeFilter::feedbackForResonance(requested.resonance));
        mix.setTarget(requested.mix);
        saturation.setTarget(requested.saturation);
        bassKeep.setTarget(requested.bassKeep);
        sensitivityDb.setTarget(requested.sensitivityDb);
        outputDb.setTarget(requested.outputDb);
        enableTarget = enabled;
        pending = true;
    }

    void process(float* io, const float* detector, int numSamples)
    {
        if (pending)
            applyActive();
        pending = false;
        const double fadeStep = 1.0 / (EnvelopeFilter::fadeSeconds * fs);
        const double lnDetector = std::pow(10.0, envf::Calibration::uncalibratedDb / 20.0);
        const double lnAudio = lnDetector;
        for (int i = 0; i < numSamples; ++i)
        {
            // The envelope the grid's control sees at this sample: one grid step minus one sample back.
            history[historyIndex] = follower.get();
            const double lagged = history[(historyIndex + history.size() - (size_t) lag) % history.size()];
            historyIndex = (historyIndex + 1) % history.size();

            const double cutoffLog2 = log2Cutoff.next(), sweepOct = sweep.next(), kRequested = feedback.next();
            const double mixNow = mix.next(), satNow = saturation.next(), keep = bassKeep.next();
            const double sens = sensitivityDb.next(), outGain = std::pow(10.0, outputDb.next() / 20.0);
            const auto goal = tapGoal(active);
            for (size_t t = 0; t < 3; ++t)
                tapGain[t] = tapGain[t] < goal[t] ? std::min(goal[t], tapGain[t] + fadeStep)
                                                  : std::max(goal[t], tapGain[t] - fadeStep);
            const double enableGoal = enableTarget ? 1.0 : 0.0;
            enableGain = enableGain < enableGoal ? std::min(enableGoal, enableGain + fadeStep)
                                                 : std::max(enableGoal, enableGain - fadeStep);

            const double m = lagged / lnDetector * std::pow(10.0, -sens / 20.0);
            const double octaves = sweepOct * EnvelopeFilter::softSweep(m);
            const double fc = std::clamp(std::exp2(cutoffLog2 + octaves), EnvelopeFilter::minCutoffHz,
                                         std::min(EnvelopeFilter::maxCutoffHz, 0.25 * fs));
            const double k = std::min(kRequested, EnvelopeFilter::ringCapFeedback(fc));
            const double g = umbriel::dsp::prewarp(fc, fs);
            const double cin = 1.0 + keep * k, a = EnvelopeFilter::loopDrive(k) / lnAudio;
            const double ap = EnvelopeFilter::preDrive(satNow) / lnAudio;
            const double wet = mixNow * EnvelopeFilter::makeupFor(satNow, k) * outGain, dryGain = (1.0 - mixNow) * outGain;

            const double x = io[i];
            follower.tick(detector != nullptr ? detector[i] : x);

            const double G = g / (1.0 + g), H = 1.0 - G;
            const double G2 = G * G, G4 = G2 * G2;
            const double S = H * (G2 * G * s1 + G2 * s2 + G * s3 + s4);
            const double w = EnvelopeFilter::shape(ap * x) / ap - k * S;
            const double kG4 = k * G4;
            double u = w / (1.0 + kG4);
            for (int it = 0; it < 2; ++it)
            {
                const double z = a * (w - kG4 * u);
                u -= (u - EnvelopeFilter::shape(z) / a) / (1.0 + kG4 * EnvelopeFilter::shapeSlope(z));
            }
            u = EnvelopeFilter::shape(a * (w - kG4 * u)) / a;
            const double v1 = (u - s1) * G, y1 = v1 + s1;
            s1 = y1 + v1;
            const double v2 = (y1 - s2) * G, y2 = v2 + s2;
            s2 = y2 + v2;
            const double v3 = (y2 - s3) * G, y3 = v3 + s3;
            s3 = y3 + v3;
            const double v4 = (y3 - s4) * G, y4 = v4 + s4;
            s4 = y4 + v4;
            if (std::abs(s1) + std::abs(s2) + std::abs(s3) + std::abs(s4) < umbriel::dsp::denormalThreshold)
                s1 = s2 = s3 = s4 = 0.0;

            const double tap = cin * (tapGain[0] * y4 + tapGain[1] * y2) + tapGain[2] * 2.0 * (y1 - y2);
            const double y = dryGain * x + wet * tap;
            io[i] = (float) (x + enableGain * (y - x));
        }
    }

private:
    std::array<umbriel::dsp::Smoother*, 8> smoothers()
    {
        return { &log2Cutoff, &sweep, &feedback, &mix, &saturation, &bassKeep, &sensitivityDb, &outputDb };
    }

    static std::array<double, 3> tapGoal(const envf::Settings& s)
    {
        if (s.voicing == envf::Voicing::bandPass)
            return { 0.0, 0.0, 1.0 };
        return s.slope == envf::Slope::deep ? std::array<double, 3> { 1.0, 0.0, 0.0 }
                                            : std::array<double, 3> { 0.0, 1.0, 0.0 };
    }

    void applyActive()
    {
        active = requested;
        using F = envf::Follower;
        if (active.response == envf::Response::smooth)
            follower.setTimes(F::smoothAttackMs, F::smoothReleaseMs, F::smoothPostMs);
        else if (active.response == envf::Response::fast)
            follower.setTimes(F::fastAttackMs, F::fastReleaseMs, 0.0);
        else
            follower.setTimes(active.attackMs, active.releaseMs, 0.0);
        follower.setLowCutHz(active.detectorLowCutHz);
    }

    envf::Settings requested, active;
    bool enableTarget = true, pending = false;
    umbriel::dsp::Smoother log2Cutoff, sweep, feedback, mix, saturation, bassKeep, sensitivityDb, outputDb;
    std::array<double, 3> tapGain {};
    double enableGain = 1.0;
    envf::Follower follower;
public:
    int lag = EnvelopeFilter::controlInterval - 1; // samples (the alignment check moves it)

private:
    std::array<double, 32> history {}; // the follower's recent outputs
    size_t historyIndex = 0;
    double s1 = 0.0, s2 = 0.0, s3 = 0.0, s4 = 0.0;
};

// K-weighted mean square (ITU-R BS.1770 at 48 kHz): the loudness measure "equal perceived level" uses.
double kWeightedPower(const std::vector<float>& x, size_t from, size_t to)
{
    struct Biquad
    {
        double b0, b1, b2, a1, a2, z1 = 0.0, z2 = 0.0;
        double tick(double v)
        {
            const double y = b0 * v + z1;
            z1 = b1 * v - a1 * y + z2;
            z2 = b2 * v - a2 * y;
            return y;
        }
    };
    Biquad shelf { 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585 };
    Biquad highPass { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 };
    double sum = 0.0;
    for (size_t i = 0; i < to; ++i)
    {
        const double y = highPass.tick(shelf.tick(x[i]));
        if (i >= from)
            sum += y * y;
    }
    return sum / (double) (to - from);
}

// An open-string DI (no CC0 DI ships with the tests, so it's modelled): a string plucked at a fifth of its length from
// the bridge and sensed as velocity by a pickup at 12 %, so harmonic n has amplitude sin(n pi 0.2) sin(n pi 0.12) / n;
// the higher harmonics die faster (tau = 1.2 s / (1 + (n f0 / 700 Hz)^2)); a 1 ms rise. Every string is plucked at the
// same relative place, so only the pitch differs. Harmonics up to 6 kHz.
std::vector<float> openString(double f0, double seconds)
{
    std::vector<float> y((size_t) (seconds * fs), 0.0f);
    for (int n = 1; n * f0 < 6000.0; ++n)
    {
        const double amplitude = std::sin(n * pi * 0.2) * std::sin(n * pi * 0.12) / n;
        const double tau = 1.2 / (1.0 + std::pow(n * f0 / 700.0, 2.0));
        for (size_t i = 0; i < y.size(); ++i)
        {
            const double t = (double) i / fs;
            y[i] += (float) (amplitude * std::sin(2.0 * pi * n * f0 * t) * std::exp(-t / tau));
        }
    }
    for (size_t i = 0; i < y.size(); ++i)
        y[i] *= (float) (1.0 - std::exp(-(double) i / fs / 0.001));
    return y;
}

// The envelope filter's peak cutoff (octaves above Cutoff) for a note, on the grid's own meter.
double peakOctaves(const envf::Settings& s, const envf::Calibration& c, const std::vector<float>& note)
{
    EnvelopeFilter f;
    f.setSettings(s);
    f.setCalibration(c);
    f.prepare(fs, 4096);
    auto x = note;
    double peak = -100.0;
    for (size_t p = 0; p + EnvelopeFilter::controlInterval <= x.size(); p += EnvelopeFilter::controlInterval)
    {
        f.process(x.data() + p, note.data() + p, EnvelopeFilter::controlInterval);
        peak = std::max(peak, std::log2(f.getCutoffHz() / s.cutoffHz));
    }
    return peak;
}

std::unique_ptr<UmbrielProcessor> makeProcessor(int blockSize = 512)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->selectProfile({}); // uncalibrated, whatever an earlier test left selected
    processor->setRateAndBufferSizeDetails(fs, blockSize);
    processor->prepareToPlay(fs, blockSize);
    return processor;
}

void setParameter(juce::AudioProcessor& processor, const char* id, float plainValue)
{
    for (auto* parameter : processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter); ranged != nullptr && ranged->getParameterID() == id)
        {
            ranged->setValueNotifyingHost(ranged->convertTo0to1(plainValue));
            return;
        }
    jassertfalse;
}

float getParameter(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

std::vector<float> render(juce::AudioProcessor& processor, const std::vector<float>& input, int block = 512)
{
    std::vector<float> output(input.size());
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;
    for (size_t position = 0; position < input.size(); position += (size_t) block)
    {
        const int n = (int) std::min<size_t>((size_t) block, input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);
        processor.processBlock(buffer, midi);
        std::copy_n(buffer.getReadPointer(0), n, output.begin() + (std::ptrdiff_t) position);
    }
    return output;
}

// Complex amplitude of the hz component over [from, to) (a whole number of cycles is not needed: least squares).
std::complex<double> phasorAt(const std::vector<float>& y, double hz, size_t from, size_t to)
{
    double ss = 0.0, cc = 0.0, sc = 0.0, ys = 0.0, yc = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double ph = 2.0 * pi * hz * (double) i / fs, s = std::sin(ph), c = std::cos(ph);
        ss += s * s;
        cc += c * c;
        sc += s * c;
        ys += y[i] * s;
        yc += y[i] * c;
    }
    const double det = ss * cc - sc * sc;
    return { (ys * cc - yc * sc) / det, (yc * ss - ys * sc) / det };
}

double rmsOf(const std::vector<float>& x, size_t from = 0)
{
    double sum = 0.0;
    for (size_t i = from; i < x.size(); ++i)
        sum += (double) x[i] * x[i];
    return std::sqrt(sum / (double) std::max<size_t>(1, x.size() - from));
}
} // namespace

//======================================================================================================================
class EnvFilterDeferredBlockTests : public juce::UnitTest
{
public:
    EnvFilterDeferredBlockTests() : juce::UnitTest("Envelope filter block: deferred 16 §7 tests", "EnvelopeFilter") {}

    void runTest() override
    {
        noClicks();
        stringEvenness();
    }

private:
    struct Residual
    {
        double overallDb = 0.0, worstWindowDb = -400.0;
        bool finite = true;
    };

    // Runs the filter and the exact reference through the same program (settings applied before each 64-sample block)
    // and measures the residual: overall RMS re the reference's RMS, and the worst 5 ms window re the reference's RMS.
    template <typename Program>
    Residual compare(const envf::Settings& initial, const std::vector<float>& input, Program&& program,
                     int lag = EnvelopeFilter::controlInterval - 1)
    {
        constexpr int block = 64;
        static_assert(block % EnvelopeFilter::controlInterval == 0, "settings change on grid points");
        EnvelopeFilter grid;
        grid.setSettings(initial);
        grid.prepare(fs, block);
        ExactEnvelopeFilter exact;
        exact.lag = lag;
        exact.prepare(initial, true);
        auto a = input, b = input;
        for (size_t p = 0; p < input.size(); p += block)
        {
            envf::Settings s = initial;
            bool on = true;
            program(p, s, on);
            grid.setSettings(s);
            grid.setEnabled(on);
            exact.set(s, on);
            const int n = (int) std::min<size_t>(block, input.size() - p);
            grid.process(a.data() + p, input.data() + p, n);
            exact.process(b.data() + p, input.data() + p, n);
        }
        Residual r;
        double diff = 0.0, ref = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            r.finite = r.finite && std::isfinite(a[i]);
            diff += ((double) a[i] - b[i]) * ((double) a[i] - b[i]);
            ref += (double) b[i] * b[i];
        }
        const double refRms = std::sqrt(ref / (double) a.size());
        r.overallDb = 10.0 * std::log10(std::max(diff, 1.0e-300) / std::max(ref, 1.0e-300));
        const size_t window = (size_t) (0.005 * fs);
        for (size_t w = 0; w + window <= a.size(); w += window)
        {
            double d = 0.0;
            for (size_t i = w; i < w + window; ++i)
                d += ((double) a[i] - b[i]) * ((double) a[i] - b[i]);
            r.worstWindowDb = std::max(r.worstWindowDb, toDb(std::sqrt(d / (double) window) / refRms));
        }
        return r;
    }

    // 16 §7 "No clicks": the control grid adds no clicks or zipper noise. Fast, Sweep 5, k = 3.9 on a DI phrase; Cutoff
    // automation 30 Hz <-> 12 kHz in 10 ms; Sound changes and On/off toggles. Residual <= -60 dB against the exact
    // reference, and no NaN.
    void noClicks()
    {
        beginTest("No clicks: Fast, Sweep 5, k = 3.9, Cutoff automation, Sound and On changes vs a per-sample-exact reference");
        const auto di = diPhrase(0.25, 3.0); // LN (uncalibrated) is -12 dBFS = 0.25
        expectGreaterThan(rmsOf(di), 0.01, "precondition: a DI phrase");

        envf::Settings hard = envf::soundDefaults(envf::Sound::funk);
        hard.response = envf::Response::fast;
        hard.sweepOct = 5.0;
        hard.resonance = resonanceForFeedback(3.9);
        hard.cutoffHz = 60.0;

        const auto check = [this](const juce::String& name, const Residual& r)
        {
            logMessage("  " + name + ": residual " + juce::String(r.overallDb, 1) + " dB overall, worst 5 ms window "
                       + juce::String(r.worstWindowDb, 1) + " dB");
            expect(r.finite, name + ": no NaN");
            expectLessThan(r.overallDb, -60.0, name + ": residual vs the exact reference (dB)");
            // A click is local: no 5 ms stretch may stand out either (bound -50 dB re the whole output's RMS).
            expectLessThan(r.worstWindowDb, -50.0, name + ": worst 5 ms window vs the exact reference (dB)");
        };

        // The reference is on the grid's timeline: moving its control one sample either way is clearly worse.
        {
            const auto none = [](size_t, envf::Settings&, bool&) {};
            const int lag = EnvelopeFilter::controlInterval - 1;
            const double aligned = compare(hard, di, none, lag).overallDb;
            const double early = compare(hard, di, none, lag - 1).overallDb, late = compare(hard, di, none, lag + 1).overallDb;
            logMessage("  reference alignment: " + juce::String(aligned, 1) + " dB at " + juce::String(lag)
                       + " samples, " + juce::String(early, 1) + " / " + juce::String(late, 1) + " dB one sample either side");
            expectLessThan(aligned, std::min(early, late) - 6.0, "precondition: the reference is aligned with the grid");
        }

        for (const auto voicing : { envf::Voicing::bandPass, envf::Voicing::lowPass })
        {
            auto s = hard;
            s.voicing = voicing;
            s.slope = envf::Slope::deep;
            check(juce::String(voicing == envf::Voicing::bandPass ? "Band-pass" : "Low-pass 4-pole")
                      + ", Fast, Sweep 5, k = 3.9",
                  compare(s, di, [](size_t, envf::Settings&, bool&) {}));
        }

        // Cutoff automation: 30 Hz -> 12 kHz in 10 ms (log steps every block), held, then back, every 0.25 s.
        {
            auto s = hard;
            s.sweepOct = 0.0;
            check("Cutoff automation 30 Hz <-> 12 kHz in 10 ms",
                  compare(s, di, [](size_t p, envf::Settings& settings, bool&)
                          {
                              const double t = std::fmod((double) p / fs, 0.25), ramp = std::clamp(t / 0.01, 0.0, 1.0);
                              const bool up = std::fmod((double) p / fs, 0.5) < 0.25;
                              const double x = up ? ramp : 1.0 - ramp;
                              settings.cutoffHz = 30.0 * std::pow(12000.0 / 30.0, x);
                          }));
        }

        // Sound changes every 0.3 s (voicing, slope, envelope speed, knobs), and On/off every 0.7 s.
        check("Sound and On/off changes",
              compare(envf::soundDefaults(envf::Sound::funk), di, [](size_t p, envf::Settings& settings, bool& on)
                      {
                          constexpr envf::Sound order[] = { envf::Sound::funk, envf::Sound::growl, envf::Sound::tuba,
                                                            envf::Sound::subtle };
                          settings = envf::soundDefaults(order[(size_t) ((double) p / fs / 0.3) % 4]);
                          on = ((size_t) ((double) p / fs / 0.7) % 2) == 0;
                      }));
    }

    // 16 §7 "String evenness": the same relative pluck on every open string of a five-string (B0 E1 A1 D2 G2) at equal
    // perceived (K-weighted) level should open the filter about as far: peak cutoff spread <= 0.5 oct. Calibrated on the
    // loudest of them, at each detector low cut, as the plugin calibrates. 16 §7 has this test pick the low cut's
    // default: on the modelled DI, off spreads Funk 0.50 and Growl 0.58 oct, and 60 Hz is the lowest setting that meets
    // the bound for both (0.17 oct). The spread isn't monotonic in the low cut (40 Hz 0.51 / 0.61, 80 Hz 0.32 / 0.38,
    // 150 Hz 0.16 / 0.17). Peter ruled 60 Hz the default (2026-11-05), so the bound is checked at the registry's default,
    // whatever it is: a default moved back to off fails here. Off stays a setting, pinned as before: no less even than
    // today (under 0.6 oct).
    void stringEvenness()
    {
        const auto* spec = umbriel::params::find(umbriel::params::envDetectorHpf);
        expect(spec != nullptr, "precondition: the Detector low cut parameter");
        if (spec == nullptr)
            return;
        // The plugin's mapping (PluginProcessor): below envDetectorHpfOffHz is off.
        const double defaultLowCutHz =
            spec->defaultValue < umbriel::params::envDetectorHpfOffHz ? 0.0 : (double) spec->defaultValue;
        beginTest("String evenness: the same relative pluck on B0..G2 at equal perceived level sweeps alike");
        const double strings[] = { 30.87, 41.2, 55.0, 73.42, 98.0 };
        std::vector<std::vector<float>> notes;
        for (const double f0 : strings)
        {
            auto note = openString(f0, 1.0);
            const double gain = std::pow(10.0, -20.0 / 20.0) / std::sqrt(kWeightedPower(note, 0, (size_t) (0.5 * fs)));
            for (auto& v : note)
                v *= (float) gain; // every string at -20 LKFS-ish over its first half second
            notes.push_back(std::move(note));
        }
        expect(std::all_of(notes.begin(), notes.end(), [](const auto& n) { return rmsOf(n) > 1.0e-3; }),
               "precondition: five notes");

        std::vector<double> lowCuts { 0.0, 40.0, 60.0, 80.0, 100.0, 150.0 };
        if (std::find(lowCuts.begin(), lowCuts.end(), defaultLowCutHz) == lowCuts.end())
            lowCuts.push_back(defaultLowCutHz);
        constexpr double offKnownGapOct = 0.6;
        int checkedAtDefault = 0;
        for (const auto sound : { envf::Sound::funk, envf::Sound::growl })
        {
            double bestSpread = 100.0, bestLowCut = -1.0, offSpread = 0.0;
            for (const double lowCut : lowCuts)
            {
                auto s = envf::soundDefaults(sound);
                s.detectorLowCutHz = lowCut;
                // LN: the note the detector hears loudest at this low cut (so every note sits at or below LN).
                envf::Calibration ln;
                double lnDb = -400.0;
                for (const auto& note : notes)
                {
                    const auto c = EnvelopeFilter::measureCalibration(note.data(), (int) note.size(), fs, lowCut);
                    const double db = s.response == envf::Response::fast ? c.fastDb : c.smoothDb;
                    if (db > lnDb)
                    {
                        lnDb = db;
                        ln = c;
                    }
                }
                juce::String line;
                double lo = 100.0, hi = -100.0;
                for (size_t n = 0; n < notes.size(); ++n)
                {
                    const double oct = peakOctaves(s, ln, notes[n]);
                    lo = std::min(lo, oct);
                    hi = std::max(hi, oct);
                    line << juce::String(oct, 2) << " ";
                }
                const double spread = hi - lo;
                logMessage("  " + juce::String(sound == envf::Sound::funk ? "Funk" : "Growl") + ", low cut "
                           + (lowCut > 0.0 ? juce::String(lowCut, 0) + " Hz" : juce::String("off")) + ": peaks B..G "
                           + line + "oct, spread " + juce::String(spread, 2) + " oct");
                expectWithinAbsoluteError(hi, s.sweepOct, 0.1, "precondition: LN opens Sweep");
                if (lowCut <= 0.0)
                {
                    offSpread = spread;
                    // Off misses 16 §7's 0.5 bound; it must not get less even than it is today.
                    expectLessThan(spread, offKnownGapOct,
                                   juce::String(sound == envf::Sound::funk ? "Funk" : "Growl")
                                       + ": spread with the detector low cut off (oct)");
                }
                if (std::abs(lowCut - defaultLowCutHz) < 1.0e-9)
                {
                    ++checkedAtDefault;
                    expectLessThan(spread, 0.5, juce::String(sound == envf::Sound::funk ? "Funk" : "Growl")
                                                    + ": spread at the default detector low cut ("
                                                    + (defaultLowCutHz > 0.0 ? juce::String(defaultLowCutHz, 0) + " Hz"
                                                                             : juce::String("off"))
                                                    + ") (oct)");
                }
                if (spread < bestSpread)
                {
                    bestSpread = spread;
                    bestLowCut = lowCut;
                }
            }
            logMessage("  best low cut " + juce::String(bestLowCut, 0) + " Hz (spread " + juce::String(bestSpread, 2)
                       + " oct); off " + juce::String(offSpread, 3) + " oct");
        }
        expectEquals(checkedAtDefault, 2, "precondition: Funk and Growl checked at the default low cut");
    }
};

static EnvFilterDeferredBlockTests envFilterDeferredBlockTests;

//======================================================================================================================
class EnvFilterDeferredWiringTests : public juce::UnitTest
{
public:
    EnvFilterDeferredWiringTests() : juce::UnitTest("Envelope filter wiring: Split common-mode", "Wiring") {}

    void runTest() override { splitCommonMode(); }

private:
    // 16 §7 "Split common-mode": the filter sits before the split, so its phase is common to both bands and the sum
    // stays coherent. Identity capture, Split mode, a fixed band-pass (and a resonant 4-pole low-pass): at every Split
    // setting, output with the filter on / output with it off = the filter's own response (the block's, measured the
    // same way) within 0.2 dB, at tones either side of the split and at it.
    void splitCommonMode()
    {
        beginTest("Split common-mode: identity capture, Split mode, fixed cutoff: output = the filter's response ± 0.2 dB");
        constexpr float amplitude = 0.01f; // well below LN, so both shapers are linear
        const double tones[] = { 45.0, 70.0, 110.0, 150.0, 220.0, 330.0, 500.0, 800.0, 1300.0, 2500.0 };
        const auto measure = [&](UmbrielProcessor& p, double hz)
        {
            const auto input = test_signals::sine(fs, hz, (size_t) (0.6 * fs), amplitude);
            const auto out = render(p, input);
            return phasorAt(out, hz, (size_t) (0.3 * fs), out.size());
        };
        struct Voice
        {
            const char* name;
            bool bandPass;
            float cutoffHz, resonance;
        };
        double worst = 0.0;
        for (const Voice voice : { Voice { "band-pass 250 Hz, Resonance 4", true, 250.0f, 4.0f },
                                   Voice { "4-pole low-pass 400 Hz, Resonance 6", false, 400.0f, 6.0f } })
        {
            // The block's own response at each tone, the same settings as the plugin's parameters below.
            envf::Settings s;
            s.voicing = voice.bandPass ? envf::Voicing::bandPass : envf::Voicing::lowPass;
            s.slope = envf::Slope::deep;
            s.sweepOct = 0.0;
            s.cutoffHz = voice.cutoffHz;
            s.resonance = voice.resonance;
            s.mix = 1.0;
            s.saturation = 0.0;
            s.bassKeep = 1.0;
            std::vector<double> blockDb;
            for (const double hz : tones)
            {
                EnvelopeFilter f;
                f.setSettings(s);
                f.prepare(fs, 512);
                const auto input = test_signals::sine(fs, hz, (size_t) (0.6 * fs), amplitude);
                auto out = input;
                f.process(out.data(), (int) out.size());
                blockDb.push_back(toDb(std::abs(phasorAt(out, hz, (size_t) (0.3 * fs), out.size()))
                                       / std::abs(phasorAt(input, hz, (size_t) (0.3 * fs), input.size()))));
            }

            for (const float splitHz : { 80.0f, 150.0f, 300.0f, 600.0f })
            {
                auto p = makeProcessor();
                expectEquals(p->loadModel(Slot::model, test_dsp::identity(fs)), juce::String());
                setParameter(*p, ids::mode, (float) ids::modeSplit);
                setParameter(*p, ids::splitFreq, splitHz);
                setParameter(*p, ids::lowGlue, 0.0f);
                expect(juce::roundToInt(getParameter(*p, ids::mode)) == ids::modeSplit
                           && std::abs(getParameter(*p, ids::splitFreq) - splitHz) < 0.5f,
                       "precondition: Split mode at " + juce::String(splitHz, 0) + " Hz");
                std::vector<std::complex<double>> off;
                for (const double hz : tones)
                    off.push_back(measure(*p, hz));
                setParameter(*p, ids::envOn, 1.0f);
                setParameter(*p, ids::envVoice, voice.bandPass ? 1.0f : 0.0f);
                setParameter(*p, ids::envPoles, 0.0f);
                setParameter(*p, ids::envSweep, 0.0f);
                setParameter(*p, ids::envCutoff, voice.cutoffHz);
                setParameter(*p, ids::envResonance, voice.resonance);
                setParameter(*p, ids::envSaturation, 0.0f);
                setParameter(*p, ids::envMix, 100.0f);
                setParameter(*p, ids::envBassKeep, 100.0f);
                expect(std::abs(getParameter(*p, ids::envCutoff) - voice.cutoffHz) < 1.0e-3f
                           && std::abs(getParameter(*p, ids::envResonance) - voice.resonance) < 1.0e-4f
                           && (bool) getParameter(*p, ids::envOn),
                       "precondition: the plugin's filter is on with the block's settings");
                juce::String line;
                for (size_t t = 0; t < std::size(tones); ++t)
                {
                    expectGreaterThan(std::abs(off[t]), 0.5 * amplitude, "precondition: the path passes the tone");
                    const double ratioDb = toDb(std::abs(measure(*p, tones[t]) / off[t]));
                    const double error = ratioDb - blockDb[t];
                    worst = std::max(worst, std::abs(error));
                    line << juce::String(error, 2) << " ";
                    expectWithinAbsoluteError(ratioDb, blockDb[t], 0.2,
                                              juce::String(voice.name) + ", Split " + juce::String(splitHz, 0) + " Hz, "
                                                  + juce::String(tones[t], 0) + " Hz: on/off vs the filter's response (dB)");
                }
                logMessage("  " + juce::String(voice.name) + ", Split " + juce::String(splitHz, 0)
                           + " Hz: error per tone " + line + "dB");
            }
        }
        logMessage("  worst error " + juce::String(worst, 3) + " dB");
    }
};

static EnvFilterDeferredWiringTests envFilterDeferredWiringTests;

//======================================================================================================================
class EnvFilterShippedTests : public juce::UnitTest
{
public:
    EnvFilterShippedTests() : juce::UnitTest("Umbriel Bass: Shipped (envelope filter)", "Shipped") {}

    void runTest() override
    {
        beginTest("Shipped VST3 plays the envelope filter: a restored session with it on matches in-process output");
        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> types;
        format.findAllTypesForFile(types, UMBRIEL_VST3_PATH);
        expectEquals(types.size(), 1, "VST3 not found at " + juce::String(UMBRIEL_VST3_PATH));
        juce::String error;
        auto plugin = types.size() == 1 ? format.createInstanceFromDescription(*types[0], fs, 512, error) : nullptr;
        expect(plugin != nullptr, "Couldn't instantiate VST3: " + error);
        if (plugin == nullptr)
            return;

        // A DI session with the filter on, every main knob off its default (the Sound macro runs only in the editor).
        auto reference = makeProcessor();
        auto filterOff = makeProcessor();
        setParameter(*reference, ids::envOn, 1.0f);
        setParameter(*reference, ids::envVoice, 1.0f);
        setParameter(*reference, ids::envSweep, 4.0f);
        setParameter(*reference, ids::envCutoff, 180.0f);
        setParameter(*reference, ids::envResonance, 6.0f);
        setParameter(*reference, ids::envMix, 80.0f);
        setParameter(*reference, ids::envSaturation, 40.0f);
        // Prepared again, so the reference starts at these settings as the hosted copy does (no 20 ms glides).
        reference->prepareToPlay(fs, 512);
        juce::MemoryBlock pluginState;
        reference->getStateInformation(pluginState);
        juce::XmlElement hostState("VST3PluginState");
        hostState.createNewChildElement("IComponent")->addTextElement(pluginState.toBase64Encoding());
        juce::MemoryBlock hostBlob;
        juce::AudioProcessor::copyXmlToBinary(hostState, hostBlob);
        plugin->setStateInformation(hostBlob.getData(), (int) hostBlob.getSize());

        plugin->setRateAndBufferSizeDetails(fs, 512);
        plugin->prepareToPlay(fs, 512);
        const auto signal = diPhrase(0.25, 2.0);
        const auto hosted = render(*plugin, signal);
        const auto inProcess = render(*reference, signal);
        const auto plain = render(*filterOff, signal);
        plugin->releaseResources();

        // Skip 100 ms, as the A2 test does (any ramp a restore and a prepare might still start).
        constexpr size_t settled = 4800;
        std::vector<float> difference, filtered;
        for (size_t i = settled; i < hosted.size(); ++i)
        {
            difference.push_back(hosted[i] - inProcess[i]);
            filtered.push_back(inProcess[i] - plain[i]);
        }
        const double level = rmsOf(inProcess, settled);
        logMessage("  the filter's effect " + juce::String(toDb(rmsOf(filtered) / level), 1)
                   + " dB re the output; hosted vs in-process " + juce::String(toDb(rmsOf(difference) / level), 1) + " dB");
        expectGreaterThan(level, 1.0e-3, "precondition: output");
        expectGreaterThan(rmsOf(filtered), 0.1 * level, "precondition: the filter changes the output");
        expectLessThan(rmsOf(difference), level * 1.0e-4, "hosted VST3 vs in-process, filter on");
    }
};

static EnvFilterShippedTests envFilterShippedTests;
