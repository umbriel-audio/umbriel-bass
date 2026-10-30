// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "LevelLock.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <exception>
#include <iterator>
#include <limits>

namespace engine::levellock
{
namespace
{
constexpr double maxGainDb = 24.0;
constexpr int maxMatchDelaySamples = 8192;

struct Rendered
{
    std::vector<float> di, clean, amp;
};

// In-place radix-2 FFT (size a power of two); the inverse is scaled by 1 / size.
void fft(std::vector<std::complex<double>>& a, bool inverse)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (size_t length = 2; length <= n; length <<= 1)
    {
        const double angle = (inverse ? 2.0 : -2.0) * umbriel::dsp::pi / (double) length;
        for (size_t k = 0; k < length / 2; ++k)
        {
            const std::complex<double> w = std::polar(1.0, angle * (double) k);
            for (size_t i = k; i < n; i += length)
            {
                const auto u = a[i], v = a[i + length / 2] * w;
                a[i] = u + v;
                a[i + length / 2] = u - v;
            }
        }
    }
    if (inverse)
        for (auto& x : a)
            x /= (double) n;
}

// Linear convolution with a fixed impulse response, one FFT pair per call: two real signals go through at once (as
// the real and imaginary parts), since the response is real.
class Convolver
{
public:
    Convolver(const std::vector<float>& response, size_t signalLength)
    {
        while (size < signalLength + response.size())
            size <<= 1;
        spectrum.assign(size, {});
        for (size_t i = 0; i < response.size(); ++i)
            spectrum[i] = response[i];
        fft(spectrum, false);
    }

    // a = a * response and b = b * response (b may be null; same length as a), truncated to their length (at most
    // signalLength).
    void apply(std::vector<float>& a, std::vector<float>* b) const
    {
        std::vector<std::complex<double>> x(size);
        for (size_t i = 0; i < a.size(); ++i)
            x[i] = { (double) a[i], b != nullptr ? (double) (*b)[i] : 0.0 };
        fft(x, false);
        for (size_t k = 0; k < size; ++k)
            x[k] *= spectrum[k];
        fft(x, true);
        for (size_t i = 0; i < a.size(); ++i)
        {
            a[i] = (float) x[i].real();
            if (b != nullptr)
                (*b)[i] = (float) x[i].imag();
        }
    }

private:
    size_t size = 1;
    std::vector<std::complex<double>> spectrum;
};

// The cab as the engine places it (Engine::processSplit): cab(DI + amp + w clean) + (1 - w) clean, the clean bypass
// delayed by the cab's own delay. The cab is linear, so each output is convolved on its own.
void applyCab(Rendered& r, const Convolver& cab, bool wholeRig, int cabDelay)
{
    cab.apply(r.di, &r.amp);
    if (wholeRig)
    {
        cab.apply(r.clean, nullptr);
    }
    else if (cabDelay > 0)
    {
        const auto d = std::min((size_t) cabDelay, r.clean.size());
        std::move_backward(r.clean.begin(), r.clean.end() - (std::ptrdiff_t) d, r.clean.end());
        std::fill(r.clean.begin(), r.clean.begin() + (std::ptrdiff_t) d, 0.0f);
    }
}

std::optional<Rendered> render(NamModel& capture, const Inputs& inputs, const ModeMix& mix, const std::vector<float>& x,
                               double sampleRate, int maxBlockSize, const std::atomic<bool>* cancel,
                               const Convolver* cab, int cabDelay)
{
    capture.prepare(sampleRate, maxBlockSize); // resets the capture's state
    SplitPath path;
    // N13: the correction each mode plays with: Blend's fit for the full-range shapes, the Split grid's otherwise.
    const bool fullRange = mix.cleanFullRange > 0.5f;
    const auto& p = inputs.split;
    const auto selection = autoalign::select(inputs.alignment, p.splitHz, p.lr4, fullRange);
    const auto alignment = autoalign::applyManual(selection.correction, p.align,
                                                  autoalign::rotationHz(p.splitHz, fullRange), sampleRate);
    path.prepare(sampleRate, maxBlockSize, maxMatchDelaySamples, inputs.split, inputs.cabInPath, mix, alignment);
    const double delay = capture.getResampler() != nullptr ? capture.getResampler()->getMeasuredDelay() : 0.0;
    const umbriel::dsp::MatchedDelay::Fade fade { delay, delay, false, 0, 1 };

    Rendered out;
    for (auto* v : { &out.di, &out.clean, &out.amp })
        v->resize(x.size());
    std::vector<float> block((size_t) maxBlockSize), captured((size_t) maxBlockSize);
    for (size_t start = 0; start < x.size(); start += (size_t) maxBlockSize)
    {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed))
            return std::nullopt;
        const int n = (int) std::min((size_t) maxBlockSize, x.size() - start);
        for (int i = 0; i < n; ++i)
            block[(size_t) i] = x[start + (size_t) i] * inputs.inputGain;
        path.processPre(block.data(), n);
        capture.process(path.ampBand(), captured.data(), n);
        for (int i = 0; i < n; ++i)
            path.ampBand()[i] = captured[(size_t) i] * inputs.captureGain;
        path.processPost(n, fade);
        std::copy(path.diOut(), path.diOut() + n, out.di.begin() + (std::ptrdiff_t) start);
        std::copy(path.cleanBand(), path.cleanBand() + n, out.clean.begin() + (std::ptrdiff_t) start);
        std::copy(path.ampOut(), path.ampOut() + n, out.amp.begin() + (std::ptrdiff_t) start);
    }
    if (cab != nullptr)
        applyCab(out, *cab, inputs.split.cabWholeRig, cabDelay);
    return out;
}

std::vector<float> mixed(const std::vector<float>& a, float wa, const std::vector<float>& b, float wb)
{
    std::vector<float> y(a.size());
    for (size_t i = 0; i < y.size(); ++i)
        y[i] = wa * a[i] + wb * b[i];
    return y;
}
} // namespace

bool Inputs::sameTableAs(const Inputs& o) const noexcept
{
    const auto& a = split;
    const auto& b = o.split;
    return a.splitHz == b.splitHz && a.lr4 == b.lr4 && a.overlapOct == b.overlapOct && a.cleanGain == b.cleanGain
           && a.ampGain == b.ampGain && a.lowGluePercent == b.lowGluePercent && a.driveDb == b.driveDb
           && a.gruntDb == b.gruntDb && a.attackDb == b.attackDb && a.fizzAuto == b.fizzAuto && a.fizzHz == b.fizzHz
           && a.cleanLpfOn == b.cleanLpfOn && (!a.cleanLpfOn || a.cleanLpfHz == b.cleanLpfHz) && a.ampHpfOn == b.ampHpfOn
           && (!a.ampHpfOn || a.ampHpfHz == b.ampHpfHz) && inputGain == o.inputGain && captureGain == o.captureGain
           && cabInPath == o.cabInPath && cab == o.cab && (cab == nullptr || a.cabWholeRig == b.cabWholeRig)
           && a.align == b.align && alignment == o.alignment;
}

std::optional<std::vector<float>> cabResponse(NamModel& cab, double sampleRate, int maxBlockSize,
                                              const std::atomic<bool>* cancel)
{
    constexpr float amplitude = 0.25f;         // -12 dBFS, the phrase's peak
    constexpr double floorRatio = 1.0e-6;      // -120 dB of the response's peak
    const auto quietLength = (size_t) 4096;    // that long below the floor ends it
    const auto maxLength = (size_t) std::lround(maxCabResponseSeconds * sampleRate);
    const auto block = (size_t) std::max(1, maxBlockSize);

    cab.prepare(sampleRate, maxBlockSize); // resets its state
    std::vector<float> response, in(block, 0.0f), out(block, 0.0f);
    response.reserve(maxLength);
    double peak = 0.0;
    size_t loudEnd = 0; // one past the last sample above the floor
    while (response.size() < maxLength && (peak == 0.0 || response.size() < loudEnd + quietLength))
    {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed))
            return std::nullopt;
        const auto n = std::min(block, maxLength - response.size());
        std::fill(in.begin(), in.end(), 0.0f);
        if (response.empty())
            in[0] = amplitude;
        cab.process(in.data(), out.data(), (int) n);
        for (size_t i = 0; i < n; ++i)
        {
            const float y = out[i] / amplitude;
            if (!std::isfinite(y))
                return std::vector<float>(); // a broken cab: left out
            response.push_back(y);
            peak = std::max(peak, (double) std::abs(y));
            if (std::abs(y) > floorRatio * peak)
                loudEnd = response.size();
        }
    }
    response.resize(loudEnd);
    return response;
}

std::vector<float> phrase(double sampleRate)
{
    constexpr double notes[] = { 98.0, 41.2034, 55.0, 73.4162, 97.9989 }; // G2 (warm-up), E1, A1, D2, G2
    const auto noteLength = (size_t) std::lround(noteSeconds * sampleRate);
    std::vector<float> y(noteLength * std::size(notes), 0.0f);
    for (size_t note = 0; note < std::size(notes); ++note)
    {
        const double f0 = notes[note];
        const int harmonics = (int) std::floor(6000.0 / f0);
        for (size_t i = 0; i < noteLength; ++i)
        {
            const double t = (double) i / sampleRate;
            double v = 0.0;
            for (int h = 1; h <= harmonics; ++h)
                v += std::sin(2.0 * umbriel::dsp::pi * f0 * h * t) / h;
            const double envelope = std::min(1.0, t / 0.005) * std::exp(-t / 0.5);
            y[note * noteLength + i] = (float) (v * envelope);
        }
    }
    // A one-pole low-pass at 2 kHz, then normalised to a -12 dBFS peak.
    const double a = std::exp(-2.0 * umbriel::dsp::pi * 2000.0 / sampleRate);
    double state = 0.0;
    float peak = 0.0f;
    for (auto& s : y)
    {
        state = (1.0 - a) * s + a * state;
        s = (float) state;
        peak = std::max(peak, std::abs(s));
    }
    const float scale = peak > 0.0f ? 0.25f / peak : 0.0f;
    for (auto& s : y)
        s *= scale;
    return y;
}

double loudnessDb(const std::vector<float>& signal, double sampleRate, size_t from)
{
    const auto hp = umbriel::dsp::SvfCoeffs::make(30.0, 1.0 / std::sqrt(2.0), sampleRate);
    const auto lp = umbriel::dsp::SvfCoeffs::make(5000.0, 1.0 / std::sqrt(2.0), sampleRate);
    umbriel::dsp::SvfState a, b;
    double sum = 0.0;
    size_t count = 0;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        const double y = b.tick(lp, a.tick(hp, signal[i]).high).low;
        if (i >= from)
        {
            sum += y * y;
            ++count;
        }
    }
    if (count == 0 || !std::isfinite(sum) || sum <= 0.0)
        return -std::numeric_limits<double>::infinity();
    return 10.0 * std::log10(sum / (double) count);
}

std::optional<LevelLockGains> compute(NamModel& capture, const Inputs& inputs, double sampleRate, int maxBlockSize,
                                      const std::atomic<bool>* cancel, const std::vector<float>* cabImpulse)
{
    const auto x = phrase(sampleRate);
    const auto from = (size_t) std::lround(warmupNotes * noteSeconds * sampleRate);
    const auto& p = inputs.split;

    // The cab, as its impulse response (measured here unless the caller already has it).
    std::optional<std::vector<float>> measured;
    if (inputs.cab != nullptr && cabImpulse == nullptr)
    {
        measured = cabResponse(*inputs.cab, sampleRate, maxBlockSize, cancel);
        if (!measured)
            return std::nullopt;
        cabImpulse = &*measured;
    }
    std::optional<Convolver> convolver;
    int cabDelay = 0;
    if (inputs.cab != nullptr && cabImpulse != nullptr && !cabImpulse->empty())
    {
        convolver.emplace(*cabImpulse, x.size());
        if (const auto* resampler = inputs.cab->getResampler())
            cabDelay = (int) std::lround(resampler->getMeasuredDelay());
    }
    const Convolver* cab = convolver ? &*convolver : nullptr;

    // Split shapes (the DI comes with it), full-range shapes with Blend's filters, and full range without the Amp HPF
    // for Amp mode (the same render when the HPF is off).
    ModeMix splitShapes;
    splitShapes.di = splitShapes.clean = splitShapes.amp = 1.0f;
    ModeMix fullShapes = splitShapes;
    fullShapes.cleanFullRange = fullShapes.ampFullRange = 1.0f;
    fullShapes.cleanLpf = p.cleanLpfOn ? 1.0f : 0.0f;
    fullShapes.ampHpf = p.ampHpfOn ? 1.0f : 0.0f;
    ModeMix ampShapes = fullShapes;
    ampShapes.ampHpf = 0.0f;

    const auto s = render(capture, inputs, splitShapes, x, sampleRate, maxBlockSize, cancel, cab, cabDelay);
    if (!s)
        return std::nullopt;
    const auto f = render(capture, inputs, fullShapes, x, sampleRate, maxBlockSize, cancel, cab, cabDelay);
    if (!f)
        return std::nullopt;
    std::optional<Rendered> a;
    if (p.ampHpfOn)
    {
        a = render(capture, inputs, ampShapes, x, sampleRate, maxBlockSize, cancel, cab, cabDelay);
        if (!a)
            return std::nullopt;
    }
    const auto& ampOnly = p.ampHpfOn ? a->amp : f->amp;

    const double reference = loudnessDb(mixed(s->clean, 1.0f, s->amp, 1.0f), sampleRate, from);
    const auto gainTo = [&](const std::vector<float>& y)
    {
        const double level = loudnessDb(y, sampleRate, from);
        if (!std::isfinite(reference) || !std::isfinite(level))
            return 1.0f;
        return (float) std::pow(10.0, std::clamp(reference - level, -maxGainDb, maxGainDb) / 20.0);
    };

    LevelLockGains gains;
    const ModeMix none;
    for (int i = 0; i < LevelLockGains::points; ++i)
    {
        const float b = (float) i / (float) (LevelLockGains::points - 1);
        const auto sm = ModeMix::make(Mode::split, b, p, 1.0f, none);
        gains.split[(size_t) i] = gainTo(mixed(s->clean, sm.clean, s->amp, sm.amp));
        const auto bm = ModeMix::make(Mode::blend, b, p, 1.0f, none);
        gains.blend[(size_t) i] = gainTo(mixed(f->clean, bm.clean, f->amp, bm.amp));
    }
    gains.amp = gainTo(ampOnly);
    gains.di = gainTo(s->di);
    return gains;
}

Worker::Worker(Deliver deliverToUse) : deliver(std::move(deliverToUse)), thread([this] { run(); }) {}

Worker::~Worker()
{
    {
        const std::lock_guard<std::mutex> lock(mutex);
        quit = true;
        pending.reset();
        cancelRunning.store(true);
    }
    wake.notify_all();
    thread.join();
}

void Worker::request(std::shared_ptr<NamModel> shadow, const Inputs& inputs, double sampleRate, int maxBlockSize,
                     int generation)
{
    {
        const std::lock_guard<std::mutex> lock(mutex);
        pending = Job { std::move(shadow), inputs, sampleRate, maxBlockSize, generation };
        if (running)
            cancelRunning.store(true);
    }
    wake.notify_all();
}

void Worker::cancel()
{
    const std::lock_guard<std::mutex> lock(mutex);
    pending.reset();
    if (running)
        cancelRunning.store(true);
}

bool Worker::waitUntilIdle(int timeoutMs)
{
    std::unique_lock<std::mutex> lock(mutex);
    return idle.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return !running && !pending; });
}

bool Worker::isBusy()
{
    const std::lock_guard<std::mutex> lock(mutex);
    return running || pending.has_value();
}

void Worker::run()
{
    // The last cab's impulse response, measured once per cab (and rate), not on every recompute.
    std::shared_ptr<NamModel> measuredCab;
    double measuredRate = 0.0;
    std::vector<float> measuredResponse;

    for (;;)
    {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock, [this] { return quit || pending.has_value(); });
            if (quit)
                return;
            job = std::move(*pending);
            pending.reset();
            running = true;
            cancelRunning.store(false);
        }

        std::optional<LevelLockGains> gains;
        if (job.shadow != nullptr)
        {
            try
            {
                bool ready = true;
                if (job.inputs.cab != nullptr && (job.inputs.cab != measuredCab || job.sampleRate != measuredRate))
                {
                    measuredCab.reset();
                    if (auto response = cabResponse(*job.inputs.cab, job.sampleRate, job.maxBlockSize, &cancelRunning))
                    {
                        measuredResponse = std::move(*response);
                        measuredCab = job.inputs.cab;
                        measuredRate = job.sampleRate;
                    }
                    else
                    {
                        ready = false; // cancelled
                    }
                }
                if (ready)
                    gains = compute(*job.shadow, job.inputs, job.sampleRate, job.maxBlockSize, &cancelRunning,
                                    job.inputs.cab != nullptr ? &measuredResponse : nullptr);
            }
            catch (const std::exception&)
            {
                gains.reset(); // a shadow that can't render leaves the gains as they are
            }
        }
        if (gains)
            deliver(*gains, job.generation);

        {
            const std::lock_guard<std::mutex> lock(mutex);
            running = false;
        }
        idle.notify_all();
    }
}
} // namespace engine::levellock
