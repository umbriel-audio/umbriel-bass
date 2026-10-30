// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AutoAlign.h"

#include <chrono>
#include <cstring>
#include <exception>
#include <stdexcept>

#include "../NamModel.h"
#include "../dsp/Filters.h"

namespace engine::autoalign
{
namespace
{
using umbriel::analysis::AllpassType;

double finiteOr(double value, double fallback)
{
    return std::isfinite(value) ? value : fallback;
}

Correction sanitised(Correction c)
{
    c.allpassInvert = false; // never fitted (manual Phase rotate only)
    c.cleanDelayMs = std::clamp(finiteOr(c.cleanDelayMs, 0.0), 0.0, maxDelayMs);
    const bool allpassValid = c.allpass != AllpassType::none && std::isfinite(c.allpassHz) && c.allpassHz > 0.0
                              && (c.allpass == AllpassType::firstOrder || (std::isfinite(c.allpassQ) && c.allpassQ > 0.0));
    if (!allpassValid)
    {
        c.allpass = AllpassType::none;
        c.allpassOnAmp = false;
        c.allpassHz = c.allpassQ = 0.0;
    }
    else if (c.allpass == AllpassType::firstOrder)
    {
        c.allpassQ = 0.0;
    }
    return c;
}

// NaN never compares equal, so a stored or compared table never holds one.
double sanitisedNotch(double db)
{
    return std::isnan(db) ? std::numeric_limits<double>::infinity() : db;
}

FitStatus statusFrom(int value)
{
    return value == (int) FitStatus::locked ? FitStatus::locked
                                            : value == (int) FitStatus::ok ? FitStatus::ok : FitStatus::check;
}

std::array<double, gridSize> defaultGrid()
{
    std::array<double, gridSize> grid {};
    const auto values = umbriel::analysis::splitGrid();
    for (size_t i = 0; i < grid.size() && i < values.size(); ++i)
        grid[i] = values[i];
    return grid;
}

// ---- serialisation: "v1;" + comma-separated fields; doubles as 16 hex digits of their bit pattern -------------------
juce::String hexOf(double value)
{
    juce::uint64 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return juce::String::toHexString((juce::int64) bits).paddedLeft('0', 16);
}

bool doubleOf(const juce::String& text, double& out)
{
    if (text.length() != 16 || !text.containsOnly("0123456789abcdefABCDEF"))
        return false;
    const auto bits = (juce::uint64) text.getHexValue64();
    std::memcpy(&out, &bits, sizeof(out));
    return true;
}

void writeCorrection(juce::StringArray& fields, const Correction& c, FitStatus status, double notchDb)
{
    fields.add(c.invertAmp ? "1" : "0");
    fields.add(hexOf(c.cleanDelayMs));
    fields.add(juce::String((int) c.allpass));
    fields.add(c.allpassOnAmp ? "1" : "0");
    fields.add(hexOf(c.allpassHz));
    fields.add(hexOf(c.allpassQ));
    fields.add(juce::String((int) status));
    fields.add(hexOf(notchDb));
}

constexpr int fieldsPerFit = 8;

bool readCorrection(const juce::StringArray& fields, int& at, Correction& c, FitStatus& status, double& notchDb)
{
    if (at + fieldsPerFit > fields.size())
        return false;
    const auto flag = [](const juce::String& s, bool& out)
    {
        if (s != "0" && s != "1")
            return false;
        out = s == "1";
        return true;
    };
    const int type = fields[at + 2].getIntValue();
    const int statusValue = fields[at + 6].getIntValue();
    if (!flag(fields[at], c.invertAmp) || !doubleOf(fields[at + 1], c.cleanDelayMs) || type < 0 || type > 2
        || !flag(fields[at + 3], c.allpassOnAmp) || !doubleOf(fields[at + 4], c.allpassHz)
        || !doubleOf(fields[at + 5], c.allpassQ) || statusValue < 0 || statusValue > 2
        || !doubleOf(fields[at + 7], notchDb))
        return false;
    c.allpass = (AllpassType) type;
    status = statusFrom(statusValue);
    at += fieldsPerFit;
    return true;
}
} // namespace

Table tableFrom(const umbriel::analysis::Result& result)
{
    Table t;
    t.valid = true;
    // Measured: the probe worked and every fit came from it (a grid that timed out or was cancelled falls back).
    t.measured = result.measurement.valid && result.blendFit.predicted
                 && std::all_of(result.splitFits.begin(), result.splitFits.end(),
                                [](const umbriel::analysis::Fit& f) { return f.predicted; });
    t.gridHz = defaultGrid();
    for (size_t i = 0; i < t.split.size(); ++i)
    {
        if (i < result.splitFits.size())
        {
            const auto& fit = result.splitFits[i];
            t.split[i] = sanitised(fit.correction);
            t.splitStatus[i] = fit.status;
            t.splitNotchDb[i] = sanitisedNotch(fit.notchDb);
        }
        else
        {
            t.splitStatus[i] = FitStatus::check;
            t.splitNotchDb[i] = std::numeric_limits<double>::infinity();
        }
    }
    t.blend = sanitised(result.blendFit.correction);
    t.blendStatus = result.blendFit.status;
    t.blendNotchDb = sanitisedNotch(result.blendFit.notchDb);
    return t;
}

Table failedTable()
{
    Table t;
    t.valid = true;
    t.measured = false;
    t.gridHz = defaultGrid();
    t.splitStatus.fill(FitStatus::check);
    t.splitNotchDb.fill(std::numeric_limits<double>::infinity());
    t.blendStatus = FitStatus::check;
    t.blendNotchDb = std::numeric_limits<double>::infinity();
    return t;
}

juce::String serialise(const Table& t)
{
    if (!t.valid)
        return {};
    juce::StringArray fields;
    fields.add(t.measured ? "1" : "0");
    for (const double hz : t.gridHz)
        fields.add(hexOf(hz));
    for (size_t i = 0; i < t.split.size(); ++i)
        writeCorrection(fields, t.split[i], t.splitStatus[i], t.splitNotchDb[i]);
    writeCorrection(fields, t.blend, t.blendStatus, t.blendNotchDb);
    return "v1;" + fields.joinIntoString(",");
}

std::optional<Table> deserialise(const juce::String& text)
{
    if (!text.startsWith("v1;"))
        return std::nullopt;
    const auto fields = juce::StringArray::fromTokens(text.substring(3), ",", "");
    if (fields.size() != 1 + gridSize + (2 * gridSize + 1) * fieldsPerFit)
        return std::nullopt;
    Table t;
    t.valid = true;
    if (fields[0] != "0" && fields[0] != "1")
        return std::nullopt;
    t.measured = fields[0] == "1";
    int at = 1;
    double previous = 0.0;
    for (auto& hz : t.gridHz)
    {
        // A usable grid: finite, ascending Splits within the crossover's range.
        if (!doubleOf(fields[at++], hz) || !std::isfinite(hz) || hz <= previous || hz < 10.0 || hz > 20000.0)
            return std::nullopt;
        previous = hz;
    }
    for (size_t i = 0; i < t.split.size(); ++i)
        if (!readCorrection(fields, at, t.split[i], t.splitStatus[i], t.splitNotchDb[i]))
            return std::nullopt;
    if (!readCorrection(fields, at, t.blend, t.blendStatus, t.blendNotchDb))
        return std::nullopt;
    // Values a damaged session could carry are brought back in range; a sane table comes back bit-identical.
    for (size_t i = 0; i < t.split.size(); ++i)
    {
        t.split[i] = sanitised(t.split[i]);
        t.splitNotchDb[i] = sanitisedNotch(t.splitNotchDb[i]);
    }
    t.blend = sanitised(t.blend);
    t.blendNotchDb = sanitisedNotch(t.blendNotchDb);
    return t;
}

// "s1;" + capture sha, cab sha, drive, grunt, attack (float bits), cabInPath, cabWholeRig, probe level + ";" + table.
juce::String serialise(const StoredFit& s)
{
    const auto table = serialise(s.table);
    if (table.isEmpty())
        return {};
    const auto floatHex = [](float value) { return hexOf((double) value); };
    juce::StringArray fields { s.captureSha, s.cabSha, floatHex(s.driveDb), floatHex(s.gruntDb), floatHex(s.attackDb),
                               s.cabInPath ? "1" : "0", s.cabWholeRig ? "1" : "0", hexOf(s.probeLevelDb) };
    return "s1;" + fields.joinIntoString(",") + ";" + table;
}

std::optional<StoredFit> deserialiseStored(const juce::String& text)
{
    if (!text.startsWith("s1;"))
        return std::nullopt;
    const auto rest = text.substring(3);
    const auto head = rest.upToFirstOccurrenceOf(";", false, false);
    if (head.length() == rest.length())
        return std::nullopt;
    const auto table = deserialise(rest.fromFirstOccurrenceOf(";", false, false));
    const auto fields = juce::StringArray::fromTokens(head, ",", "");
    if (!table.has_value() || fields.size() != 8)
        return std::nullopt;
    const auto isSha = [](const juce::String& sha)
    { return sha.length() == 64 && sha.containsOnly("0123456789abcdef"); };
    StoredFit s;
    s.table = *table;
    s.captureSha = fields[0];
    s.cabSha = fields[1];
    double drive = 0.0, grunt = 0.0, attack = 0.0;
    if (!isSha(s.captureSha) || (s.cabSha.isNotEmpty() && !isSha(s.cabSha)) || !doubleOf(fields[2], drive)
        || !doubleOf(fields[3], grunt) || !doubleOf(fields[4], attack) || (fields[5] != "0" && fields[5] != "1")
        || (fields[6] != "0" && fields[6] != "1") || !doubleOf(fields[7], s.probeLevelDb) || !std::isfinite(drive)
        || !std::isfinite(grunt) || !std::isfinite(attack) || !std::isfinite(s.probeLevelDb))
        return std::nullopt;
    s.driveDb = (float) drive;
    s.gruntDb = (float) grunt;
    s.attackDb = (float) attack;
    s.cabInPath = fields[5] == "1";
    s.cabWholeRig = fields[6] == "1";
    return s;
}

umbriel::analysis::AmpPath makeAmpPath(NamModel& capture, NamModel* cab, const FitInputs& in, double sampleRate,
                                       int maxBlockSize, const std::atomic<bool>* cancel)
{
    struct State
    {
        umbriel::dsp::Shelf grunt { umbriel::dsp::Shelf::Type::low, 250.0 };
        umbriel::dsp::Shelf attack { umbriel::dsp::Shelf::Type::high, 2500.0 };
        umbriel::dsp::DcBlocker dc;
        umbriel::dsp::FizzLpf fizz;
        bool fizzOn = false;
        float drive = 1.0f;
        std::vector<float> a, b;
    };
    auto s = std::make_shared<State>();
    const int block = std::max(1, maxBlockSize);
    s->grunt.setGainDbImmediate(in.gruntDb);
    s->attack.setGainDbImmediate(in.attackDb);
    s->grunt.prepare(sampleRate, block);
    s->attack.prepare(sampleRate, block);
    s->dc.prepare(sampleRate, block);
    // Fizz as SplitPath::setCabInPath() sets it.
    double fizzHz = 5500.0;
    if (in.fizzAuto)
        s->fizzOn = !in.cabInPath;
    else
    {
        s->fizzOn = std::isfinite(in.fizzHz) && in.fizzHz < 20000.0f;
        fizzHz = in.fizzHz;
    }
    s->fizz.prepare(sampleRate, block);
    s->fizz.setCutoffImmediate(fizzHz);
    s->drive = std::pow(10.0f, std::clamp(in.driveDb, -24.0f, 24.0f) / 20.0f);
    s->a.assign((size_t) block, 0.0f);
    s->b.assign((size_t) block, 0.0f);
    capture.prepare(sampleRate, block); // resets its state
    NamModel* cabInPath = in.cabOnHighBand ? cab : nullptr;
    if (cabInPath != nullptr)
        cabInPath->prepare(sampleRate, block);

    return [s, &capture, cabInPath, cancel, block](const float* input, float* output, int numSamples)
    {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("cancelled");
        const int n = std::min(numSamples, block);
        float* a = s->a.data();
        std::copy(input, input + n, a);
        s->grunt.process(a, n);
        s->attack.process(a, n);
        for (int i = 0; i < n; ++i)
            a[i] *= s->drive;
        capture.process(a, output, n);
        s->dc.process(output, n);
        if (s->fizzOn)
            s->fizz.process(output, n);
        if (cabInPath != nullptr)
        {
            cabInPath->process(output, s->b.data(), n);
            std::copy(s->b.begin(), s->b.begin() + n, output);
        }
        const float compensation = 1.0f / s->drive;
        for (int i = 0; i < n; ++i)
            output[i] *= compensation;
    };
}

// ---- Worker -------------------------------------------------------------------------------------------------------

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

void Worker::request(Job job)
{
    {
        const std::lock_guard<std::mutex> lock(mutex);
        pending = std::move(job);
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
    // The shadows, loaded once per capture / cab (key) and kept for re-fits; only this thread touches them.
    struct Cached
    {
        int key = -1;
        std::shared_ptr<NamModel> model;
        double size = -1.0;
    };
    Cached capture, cab;
    const auto ensure = [this](Cached& cached, const Source& source, double sampleRate)
    {
        if (cached.key != source.key || cached.model == nullptr)
        {
            cached = {};
            std::shared_ptr<NamModel> model = source.provided;
            if (model == nullptr && source.file.existsAsFile())
                model = NamModel::load(source.file);
            if (model == nullptr)
                return false;
            model->prepare(sampleRate, probeBlockSize);
            cached.key = source.key;
            cached.model = std::move(model);
        }
        if (auto* slimmable = cached.model->getSlimmable(); slimmable != nullptr && cached.size != source.slimmableSize)
        {
            slimmable->SetSlimmableSize(source.slimmableSize);
            cached.size = source.slimmableSize;
        }
        return true;
    };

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

        std::optional<Table> table;
        juce::String reason;
        try
        {
            if (!ensure(capture, job.capture, job.sampleRate))
            {
                table = failedTable();
                reason = "This capture can't be measured: playing without phase correction";
            }
            else
            {
                NamModel* cabModel = nullptr;
                if (job.cab.has_value() && ensure(cab, *job.cab, job.sampleRate))
                    cabModel = cab.model.get();
                auto inputs = job.inputs;
                inputs.cabOnHighBand = inputs.cabOnHighBand && cabModel != nullptr;
                umbriel::analysis::ProbeSettings probe;
                probe.sampleRate = job.sampleRate;
                probe.levelDbfs = job.inputs.probeLevelDb;
                probe.blockSize = probeBlockSize;
                probe.timeoutSeconds = job.timeoutSeconds;
                probe.fitTimeoutSeconds = job.fitTimeoutSeconds;
                probe.cancel = &cancelRunning;
                // The engine matches the capture's (and a high-band cab's) inner resampler delay on the clean band.
                double matched = 0.0;
                if (const auto* resampler = capture.model->getResampler())
                    matched += resampler->getMeasuredDelay();
                if (inputs.cabOnHighBand)
                    if (const auto* resampler = cabModel->getResampler())
                        matched += resampler->getMeasuredDelay();
                probe.pathDelaySamples = matched;
                umbriel::analysis::FitSettings fit;
                fit.overlapOct = inputs.overlapOct;
                fit.ampGain = std::clamp(finiteOr(inputs.ampGain, 1.0), 1.0 / 16.0, 16.0);
                probes.fetch_add(1);
                const auto path = makeAmpPath(*capture.model, cabModel, inputs, job.sampleRate, probeBlockSize,
                                              &cancelRunning);
                const auto result = umbriel::analysis::align(path, probe, fit);
                table = tableFrom(result);
                const auto& f = result.splitFits.size() > 7 ? result.splitFits[7] : result.blendFit;
                reason = f.reason;
                // What plays after a failure: the probe's broadband polarity + delay if it got that far, else nothing.
                if (!result.measurement.valid)
                    reason = juce::String("This capture can't be measured (") + result.measurement.failure + "): "
                             + (result.measurement.bulkValid ? "playing with polarity + delay fallback"
                                                             : "playing without phase correction");
            }
        }
        catch (const std::exception& e)
        {
            table = failedTable();
            reason = juce::String("This capture can't be measured (") + e.what() + "): playing without phase correction";
        }
        if (table && !cancelRunning.load())
            deliver(*table, job.generation, reason);

        {
            const std::lock_guard<std::mutex> lock(mutex);
            running = false;
        }
        idle.notify_all();
    }
}
} // namespace engine::autoalign
