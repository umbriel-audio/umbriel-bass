// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Rigs (N23), category "Rig": the CI rig validator (every embedded factory rig parses, uses only known registry IDs
// with in-range values, is DSP-only, has a name, category and description, round-trips, and plays on a prepared
// processor with no NaN at a sane level), the rig format's N23 fields, applyRig/captureRig (every rig parameter set,
// per-player ones left, calibration untouched, captureRig -> applyRig reproduces), gapless switching (no click, no
// silent block, settles within 1.5 dB of a fresh instance with that rig, zero audio-thread allocations), with and
// without a capture from NAM's example_models, the library (atomic save, bad files skipped, hostile names, ordering,
// factory rigs can't be deleted), the session's current rig, the modified marker, and the header's rig controls.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "AllocationTracker.h"
#include "PluginProcessor.h"
#include "TestSignals.h"
#include "state/RigLibrary.h"
#include "ui/HeaderBar.h"
#include "ui/RigBrowser.h"
#include "ui/UiModel.h"

namespace
{
namespace ids = umbriel::params;
namespace state = umbriel::state;
using Slot = UmbrielProcessor::Slot;
using test_signals::rms;

constexpr double fs = 48000.0;
constexpr int blockSize = 64;

// Every processor this test binary creates keeps its user rigs in a per-run temporary folder, never the player's
// real app data. Set at static-initialisation time, before main() creates anything.
struct TestRunRigs
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-rigs-" + juce::Uuid().toDashedString());

    TestRunRigs()
    {
#if JUCE_WINDOWS
        _wputenv_s(L"UMBRIEL_BASS_RIGS", dir.getFullPathName().toWideCharPointer());
#else
        setenv("UMBRIEL_BASS_RIGS", dir.getFullPathName().toRawUTF8(), 1);
#endif
    }
    ~TestRunRigs() { dir.deleteRecursively(); }
    void wipe() const { dir.deleteRecursively(); }
};
const TestRunRigs testRunRigs;

juce::File scratchDir(const juce::String& name)
{
    auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("umbriel-rig-tests-" + name + "-" + juce::Uuid().toDashedString());
    d.createDirectory();
    return d;
}

std::unique_ptr<UmbrielProcessor> makeProcessor()
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->setRateAndBufferSizeDetails(fs, blockSize);
    processor->prepareToPlay(fs, blockSize);
    // These tests compare instances that each fit the same capture. A fit that runs out of its 5 s (a Debug or
    // sanitizer build, a busy runner) plays a simpler fallback, which can pick the other polarity, so instances would
    // stop agreeing. Give every fit the time to finish, as AutoAlignTests do.
    processor->setAutoAlignTimeoutForTesting(600.0);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const char* id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    jassert(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

float getParameter(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

float tolerance(const ids::Spec& spec)
{
    return 0.5f * spec.step + 1.0e-4f * (spec.maxValue - spec.minValue);
}

// A steady bass-like tone: A2 plus two harmonics, about -15 dBFS peak at gain 1. Lengths that are a multiple of
// 0.1 s hold whole cycles, so two of them played back to back are one continuous tone.
std::vector<float> steadyTone(double seconds, double gain = 1.0)
{
    std::vector<float> v((size_t) std::lround(seconds * fs));
    const double w = juce::MathConstants<double>::twoPi * 110.0 / fs;
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = (float) (gain
                        * (0.12 * std::sin(w * (double) i) + 0.04 * std::sin(2.0 * w * (double) i + 0.4)
                           + 0.02 * std::sin(3.0 * w * (double) i + 0.9)));
    return v;
}

struct Render
{
    std::vector<float> output;
    int allocations = 0;
};

// Renders `input` in blocks; `beforeBlock(k)` runs on this (the message) thread before block k.
Render render(UmbrielProcessor& processor, const std::vector<float>& input,
              const std::function<void(size_t)>& beforeBlock = {})
{
    Render result;
    result.output.resize(input.size());
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    for (size_t k = 0, position = 0; position < input.size(); ++k, position += (size_t) blockSize)
    {
        if (beforeBlock)
            beforeBlock(k);
        const int n = (int) std::min<size_t>((size_t) blockSize, input.size() - position);
        buffer.setSize(2, n, false, false, true);
        buffer.clear();
        buffer.copyFrom(0, 0, input.data() + position, n);
        alloc_tracker::begin();
        processor.processBlock(buffer, midi);
        result.allocations += alloc_tracker::end();
        std::copy_n(buffer.getReadPointer(0), n, result.output.begin() + (std::ptrdiff_t) position);
    }
    return result;
}

double minBlockRms(const std::vector<float>& samples, size_t from, size_t to, size_t block)
{
    double m = 1.0e9;
    for (size_t b = from; b + block <= std::min(to, samples.size()); b += block)
        m = std::min(m, rms(samples, b, b + block));
    return m;
}

bool allFinite(const std::vector<float>& x)
{
    return std::all_of(x.begin(), x.end(), [](float s) { return std::isfinite(s); });
}

double toDb(double gain)
{
    return 20.0 * std::log10(std::max(gain, 1.0e-12));
}

state::Rig factoryRig(const juce::String& slug)
{
    state::RigLibrary library(scratchDir("factory"));
    state::RigLibraryEntry entry;
    library.find(state::RigLibrary::factoryPrefix + slug, entry);
    library.getDirectory().deleteRecursively();
    return entry.rig;
}

// Lets the workers (Level lock, auto-align) finish so a capture plays at its settled gains.
void settleWorkers(UmbrielProcessor& processor)
{
    processor.waitForAutoAlign();
    processor.waitForLevelLock();
}

// The largest second difference |x[i] - 2 x[i-1] + x[i-2]| for i in [from, to). A click (a step, or a sudden change
// of slope) shows up in it at full size, while a bass tone has little of it, so it is compared with what the
// unswitched sounds have at the same samples.
float maxKink(const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = std::max<size_t>(from, 2); i < std::min(to, x.size()); ++i)
        m = std::max(m, std::abs(x[i] - 2.0f * x[i - 1] + x[i - 2]));
    return m;
}

std::vector<float> joined(const Render& first, const Render& second)
{
    auto v = first.output;
    v.insert(v.end(), second.output.begin(), second.output.end());
    return v;
}

// What a switch may add on top of the unswitched sounds' own kinks: 0.005 (-46 dBFS), against a tone of about
// -15 dBFS peak. Comp's settings glide on its 16-sample control grid, so a big Comp change (Amount, Auto Gain, the
// on/off fade) starts with a staircase of gain steps that measures up to about 0.004 here; a step at the switch
// (an instant mode, cab, Limiter or makeup change) measures 0.01 and up.
constexpr float kinkFloor = 0.005f;

struct SwitchResult
{
    float switchKink = 0.0f, referenceKink = 0.0f;
    double quietestBlock = 0.0, steadyRms = 0.0, settledDb = 0.0;
    double changeDb = -300.0; // the settled output's difference from the twin that stayed, re the twin's level
    int allocations = 0;
    bool finite = true;
};

// At namespace scope (not inside the test class): clang rejects a nested struct with member initialisers as a
// default argument of a member function of its enclosing class.
struct SwitchOptions
{
    double inputGain = 1.0; // the tone's level into the plugin (the Limiter rigs need it hot)
    size_t switchBlock = 0; // the block of the second part the switch lands in (the tone's phase there)
};

std::unique_ptr<UmbrielProcessor> playing(const state::Rig& rig)
{
    auto processor = makeProcessor();
    processor->applyRig(rig);
    settleWorkers(*processor);
    return processor;
}

// Plays `from`, switches to `to` mid-stream (between blocks, as the message thread would) and compares the switch
// with two references fed the same tone: a twin that stays on `from`, and a fresh instance that starts on `to`.
// Measured from the switch's first sample (so a step at the block boundary counts) for 250 ms.
SwitchResult switchRigs(const state::Rig& from, const state::Rig& to, const SwitchOptions& options = {})
{
    SwitchResult r;
    const auto before = steadyTone(0.5, options.inputGain), after = steadyTone(1.0, options.inputGain);

    auto processor = playing(from);
    const auto a = render(*processor, before);
    const auto b = render(*processor, after, [&](size_t k) { if (k == options.switchBlock) processor->applyRig(to); });
    settleWorkers(*processor);
    const auto c = render(*processor, steadyTone(0.5, options.inputGain));

    // Rendered in order (function arguments are evaluated in an unspecified order).
    const auto playBoth = [&](UmbrielProcessor& p) {
        const auto first = render(p, before);
        return joined(first, render(p, after));
    };
    auto twin = playing(from);
    const auto stayed = playBoth(*twin);
    const auto stayedTail = render(*twin, steadyTone(0.5, options.inputGain)).output;
    auto fresh = playing(to);
    const auto started = playBoth(*fresh);
    const auto d = render(*fresh, steadyTone(0.5, options.inputGain));

    const auto out = joined(a, b);
    const size_t at = before.size() + options.switchBlock * (size_t) blockSize;
    const size_t window = (size_t) (0.25 * fs), tail = (size_t) (0.25 * fs);
    r.switchKink = maxKink(out, at, at + window);
    r.referenceKink = std::max(maxKink(stayed, at, at + window), maxKink(started, at, at + window));
    // The quietest 64-sample block across the switch, against the quietest block of the steady sound on either side
    // (a 64-sample block of a 110 Hz tone is quiet near a zero crossing anyway).
    r.steadyRms = std::min(minBlockRms(a.output, a.output.size() - tail, a.output.size(), (size_t) blockSize),
                           minBlockRms(c.output, c.output.size() - tail, c.output.size(), (size_t) blockSize));
    r.quietestBlock = minBlockRms(out, at - at % (size_t) blockSize, at + window, (size_t) blockSize);
    r.settledDb = toDb(rms(c.output, c.output.size() - tail) / std::max(1.0e-12, rms(d.output, d.output.size() - tail)));
    std::vector<float> change(tail);
    for (size_t i = 0; i < tail; ++i)
        change[i] = c.output[c.output.size() - tail + i] - stayedTail[stayedTail.size() - tail + i];
    r.changeDb = toDb(rms(change) / std::max(1.0e-12, rms(stayedTail, stayedTail.size() - tail)));
    r.allocations = a.allocations + b.allocations + c.allocations;
    r.finite = allFinite(a.output) && allFinite(b.output) && allFinite(c.output);
    return r;
}

// A mono 16-bit 48 kHz WAV impulse response: a one-pole low-pass at `cornerHz` (so two corners are two cabs).
juce::File writeImpulseResponse(const juce::File& file, double cornerHz)
{
    constexpr int length = 2048;
    const double a = std::exp(-juce::MathConstants<double>::twoPi * cornerHz / fs);
    juce::FileOutputStream out(file);
    out.setPosition(0);
    out.truncate();
    out.write("RIFF", 4);
    out.writeInt(36 + 2 * length);
    out.write("WAVEfmt ", 8);
    out.writeInt(16);
    out.writeShort(1); // PCM
    out.writeShort(1); // mono
    out.writeInt((int) fs);
    out.writeInt((int) fs * 2);
    out.writeShort(2);
    out.writeShort(16);
    out.write("data", 4);
    out.writeInt(2 * length);
    for (int i = 0; i < length; ++i)
        out.writeShort((short) std::lround(0.9 * 32767.0 * (1.0 - a) * std::pow(a, (double) i))); // DC gain 0.9
    out.flush();
    return file;
}

state::Rig withParams(state::Rig rig, std::initializer_list<std::pair<const char*, float>> changes)
{
    for (const auto& [id, v] : changes)
        rig.params[(size_t) ids::indexOf(id)] = v;
    return rig;
}
} // namespace

class RigTests : public juce::UnitTest
{
public:
    RigTests() : juce::UnitTest("Rigs and the rig library", "Rig") {}

    void runTest() override
    {
        validatorTests();
        formatTests();
        applyTests();
        switchTests();
        libraryTests();
        currentRigTests();
        headerTests();
        testRunRigs.wipe();
    }

private:
    // ---- CI rig validator -------------------------------------------------------------------------------------------
    void validatorTests()
    {
        beginTest("Validator: the embedded factory rigs are exactly the library's order, and all parse");
        {
            const auto embedded = state::RigLibrary::embeddedFactoryRigs();
            juce::StringArray slugs;
            for (const auto& e : embedded)
                slugs.add(e.slug);
            const auto& order = state::RigLibrary::factoryOrder();
            expectGreaterOrEqual(order.size(), 7, "the DI starter plus 6-8 starter rigs");
            expectEquals(slugs.size(), order.size(), "one embedded file per listed rig");
            for (const auto& slug : order)
                expect(slugs.contains(slug), slug + " is embedded");
            expectEquals(order[0], juce::String("di-starter"), "the DI starter comes first");

            state::RigLibrary library(scratchDir("validator"));
            const auto listed = library.list();
            expectEquals(library.getSkippedFiles().joinIntoString("; "), juce::String(), "no factory rig fails to parse");
            expectEquals((int) listed.size(), order.size());
            for (size_t i = 0; i < listed.size() && (int) i < order.size(); ++i)
            {
                expect(listed[i].factory);
                expectEquals(listed[i].id, "factory:" + order[(int) i], "library order");
            }
            library.getDirectory().deleteRecursively();
        }

        beginTest("Validator: factory rigs use only known IDs with in-range values, are DSP-only and fully described");
        {
            for (const auto& e : state::RigLibrary::embeddedFactoryRigs())
            {
                const auto root = juce::JSON::parse(e.json);
                const auto* params = root["params"].getDynamicObject();
                expect(params != nullptr, e.slug + ": has params");
                if (params == nullptr)
                    continue;
                for (const auto& property : params->getProperties())
                {
                    const auto id = property.name.toString();
                    const auto* spec = ids::find(id);
                    expect(spec != nullptr, e.slug + ": unknown parameter " + id);
                    if (spec == nullptr)
                        continue;
                    const auto& v = property.value;
                    if (spec->kind == ids::Kind::boolean)
                        expect(v.isBool(), e.slug + ": " + id + " is true/false");
                    else if (spec->kind == ids::Kind::choice)
                        expect(v.isString() && ids::choiceNames(*spec).contains(v.toString()),
                               e.slug + ": " + id + " names one of its choices exactly");
                    else
                        expect((v.isDouble() || v.isInt() || v.isInt64()) && (double) v >= spec->minValue
                                   && (double) v <= spec->maxValue,
                               e.slug + ": " + id + " in range");
                    expect(state::isRigParameter((size_t) ids::indexOf(spec->id)),
                           e.slug + ": " + id + " is per-player and doesn't belong in a rig");
                }

                state::Rig rig;
                expect(rig.parse(e.json).wasOk(), e.slug + ": parses");
                expect(rig.name.isNotEmpty() && rig.category.isNotEmpty() && rig.description.isNotEmpty(),
                       e.slug + ": has a name, category and description");
                for (const auto& slot : rig.slots)
                {
                    expect(!slot.refersToModel(), e.slug + ": DSP-only (references no capture or IR)");
                    expect(slot.toneId == 0 && slot.modelId == 0, e.slug + ": no TONE3000 model");
                }
                expectEquals(rig.credits.size(), 0, e.slug + ": nothing to credit in a DSP-only rig");

                state::Rig back;
                expect(back.parse(rig.toJson()).wasOk(), e.slug + ": round-trips");
                for (size_t i = 0; i < ids::registry.size(); ++i)
                    expectWithinAbsoluteError(back.params[i], rig.params[i], 1.0e-3f, e.slug + ": " + ids::registry[i].id);
                expectEquals(back.name, rig.name);
                expectEquals(back.description, rig.description);
            }
        }

        beginTest("Validator: the DI starter is the Init sound (DI mode)");
        {
            const auto rig = factoryRig("di-starter");
            const auto defaults = state::defaultParamValues();
            for (size_t i = 0; i < ids::registry.size(); ++i)
                expectWithinAbsoluteError(rig.params[i], defaults[i], tolerance(ids::registry[i]), ids::registry[i].id);
            expectEquals(juce::roundToInt(rig.params[(size_t) ids::indexOf(ids::mode)]), ids::modeDi);
        }

        beginTest("Validator: every factory rig plays on a prepared processor: finite, sane level");
        {
            for (const auto& slug : state::RigLibrary::factoryOrder())
            {
                auto processor = makeProcessor();
                const auto applied = processor->applyRig(factoryRig(slug));
                expectEquals(applied.error, juce::String(), slug + ": applies cleanly");
                const auto input = steadyTone(1.5);
                const auto out = render(*processor, input).output;
                expect(allFinite(out), slug + ": no NaN/Inf");
                const double inDb = toDb(rms(input, input.size() / 2));
                const double outDb = toDb(rms(out, out.size() / 2));
                float peak = 0.0f;
                for (const auto s : out)
                    peak = std::max(peak, std::abs(s));
                logMessage(slug + ": output " + juce::String(outDb - inDb, 2) + " dB re input, peak "
                           + juce::String(toDb(peak), 2) + " dBFS");
                expectLessThan(peak, 1.0f, slug + ": below full scale (the limiter is on)");
                expectGreaterThan(outDb - inDb, -15.0, slug + ": not much quieter than the bass");
                expectLessThan(outDb - inDb, 12.0, slug + ": not much louder than the bass");
            }
        }
    }

    // ---- Format -----------------------------------------------------------------------------------------------------
    void formatTests()
    {
        beginTest("Rig format: name/category/description and TONE3000 slot fields round-trip; zero ids aren't written");
        {
            state::Rig rig;
            rig.name = "My Rig";
            rig.category = "Live";
            rig.description = "Gig sound";
            rig.slots[state::ampSlot] = { state::rigSources::tone3000, juce::String::repeatedString("ab", 32), "Amp.nam",
                                          "Amp", 32985, 77, "A creator" };
            const auto json = rig.toJson();
            const auto v = juce::JSON::parse(json);
            expectEquals(v["name"].toString(), juce::String("My Rig"));
            expectEquals(v["category"].toString(), juce::String("Live"));
            expectEquals(v["description"].toString(), juce::String("Gig sound"));
            expectEquals(v["slots"]["amp"]["source"].toString(), juce::String("tone3000"));
            expectEquals((juce::int64) v["slots"]["amp"]["toneId"], (juce::int64) 32985);
            expectEquals((juce::int64) v["slots"]["amp"]["modelId"], (juce::int64) 77);
            expectEquals(v["slots"]["amp"]["creator"].toString(), juce::String("A creator"));
            expect(!v["slots"]["cab"].hasProperty("toneId") && !v["slots"]["cab"].hasProperty("creator"),
                   "zero ids and empty creators aren't written");
            expectEquals((int) v["version"], 1, "additive: still version 1");

            state::Rig back;
            expect(back.parse(json).wasOk());
            expectEquals(back.name, rig.name);
            expectEquals(back.category, rig.category);
            expectEquals(back.slots[state::ampSlot].toneId, (juce::int64) 32985);
            expectEquals(back.slots[state::ampSlot].modelId, (juce::int64) 77);
            expectEquals(back.slots[state::ampSlot].creator, juce::String("A creator"));
            expectEquals(back.toJson(), json, "re-save is stable");

            // Bad ids read as 0; an old rig without the fields reads with defaults.
            state::Rig odd;
            expect(odd.parse(R"({ "format": "umbriel-bass-rig", "version": 1,
                                  "slots": { "amp": { "source": "tone3000", "sha256": "x", "toneId": -4, "modelId": 1.5 } } })")
                       .wasOk());
            expectEquals(odd.slots[state::ampSlot].toneId, (juce::int64) 0);
            expectEquals(odd.slots[state::ampSlot].modelId, (juce::int64) 0);
            expect(odd.name.isEmpty() && odd.category.isEmpty());
        }

        beginTest("Rig slot <-> session reference seam: hash, file name and source map both ways");
        {
            state::RigSlot slot { state::rigSources::tone3000, juce::String::repeatedString("cd", 32), "T.nam", "T" };
            slot.toneId = 4242;
            slot.modelId = 777;
            const auto reference = UmbrielProcessor::toModelReference(slot);
            expect(reference.path.isEmpty(), "a rig's reference has no path");
            expectEquals(reference.sha256, slot.sha256);
            expectEquals(reference.source, juce::String(state::sources::tone3000));
            expect(reference.toneId == 4242 && reference.modelId == 777, "TONE3000 ids reach the session reference");
            const auto back = UmbrielProcessor::toRigSlot({ reference, state::SlotStatus::missing, state::ModelOrigin::none, {} });
            expectEquals(back.source, juce::String(state::rigSources::tone3000));
            expectEquals(back.sha256, slot.sha256);
            expectEquals(back.fileHint, juce::String("T.nam"));
            expect(back.toneId == 4242 && back.modelId == 777, "TONE3000 ids come back into the rig slot");
            expect(UmbrielProcessor::toModelReference({}).isEmpty(), "\"none\" maps to an empty reference");
            expectEquals(UmbrielProcessor::toRigSlot({}).source, juce::String(state::rigSources::none));
        }
    }

    // ---- applyRig / captureRig --------------------------------------------------------------------------------------
    void applyTests()
    {
        beginTest("applyRig sets every rig parameter and leaves the per-player ones; calibration and profile untouched");
        {
            std::mt19937 random(23);
            state::Rig rig;
            for (size_t i = 0; i < ids::registry.size(); ++i)
            {
                const auto& spec = ids::registry[i];
                std::uniform_real_distribution<float> pick(spec.minValue, spec.maxValue);
                rig.params[i] = ids::sanitise(spec, pick(random));
            }
            auto processor = makeProcessor();
            // Per-player values that differ from the rig's and from their defaults.
            const std::vector<std::pair<const char*, float>> perPlayer {
                { ids::input, 5.5f },       { ids::quality, 1.0f },      { ids::tunerMute, 1.0f },
                { ids::tunerReference, 432.0f }, { ids::outputMute, 1.0f }, { ids::compScListen, 1.0f },
                { ids::safeDi, 1.0f },      { ids::trueDi, 1.0f },
            };
            expectEquals((int) perPlayer.size(), (int) state::perPlayerParameters.size(), "every per-player parameter covered");
            for (const auto& [id, v] : perPlayer)
            {
                setParameter(*processor, id, v);
                rig.params[(size_t) ids::indexOf(id)] = ids::registry[(size_t) ids::indexOf(id)].defaultValue;
            }
            const auto calibrationBefore = processor->getCalibrationChangeCount();
            const auto profileBefore = processor->getActiveCalibration().profileId;
            const auto selectedBefore = processor->getProfileStore().getSelectedId();

            const auto result = processor->applyRig(rig);
            expectEquals(result.error, juce::String());
            int checked = 0;
            for (size_t i = 0; i < ids::registry.size(); ++i)
            {
                const auto& spec = ids::registry[i];
                if (!state::isRigParameter(i))
                    continue;
                ++checked;
                expectWithinAbsoluteError(getParameter(*processor, spec.id), rig.params[i], tolerance(spec), spec.id);
            }
            expectEquals(checked, (int) ids::registry.size() - (int) state::perPlayerParameters.size());
            for (const auto& [id, v] : perPlayer)
                expectWithinAbsoluteError(getParameter(*processor, id), v, 1.0e-3f, juce::String(id) + " is per-player: kept");
            expectEquals(processor->getCalibrationChangeCount(), calibrationBefore, "no calibration change");
            expectEquals(processor->getActiveCalibration().profileId, profileBefore, "the active profile stays");
            expectEquals(processor->getProfileStore().getSelectedId(), selectedBefore, "the selection file stays");
            const auto json = processor->captureRig("x").toJson();
            expect(!json.containsIgnoreCase("calibrat") && !json.containsIgnoreCase("profile"),
                   "a rig carries no calibration or profile");
        }

        beginTest("captureRig -> applyRig on a fresh instance reproduces the parameters and the capture");
        {
            const auto a2 = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
            auto source = makeProcessor();
            expectEquals(source->loadFile(Slot::model, a2), juce::String(), "precondition: A2 loads (and is stored)");
            std::mt19937 random(5);
            for (size_t i = 0; i < ids::registry.size(); ++i)
            {
                const auto& spec = ids::registry[i];
                if (!state::isRigParameter(i) || juce::String(spec.id).startsWith("align"))
                    continue;
                std::uniform_real_distribution<float> pick(spec.minValue, spec.maxValue);
                setParameter(*source, spec.id, ids::sanitise(spec, pick(random)));
            }
            setParameter(*source, ids::input, 7.0f); // per-player: not captured
            const auto rig = source->captureRig("Captured");
            expectEquals(rig.name, juce::String("Captured"));
            expectEquals(rig.params[(size_t) ids::indexOf(ids::input)], 0.0f, "per-player values are left at defaults");
            expect(rig.slots[state::ampSlot].refersToModel(), "the capture is referenced");
            expectEquals(rig.slots[state::ampSlot].source, juce::String(state::rigSources::file));
            expectEquals(rig.slots[state::ampSlot].fileHint, juce::String("A2.nam"));
            expect(!rig.slots[state::cabSlot].refersToModel());

            state::Rig parsed;
            expect(parsed.parse(rig.toJson()).wasOk());
            auto fresh = makeProcessor();
            const auto result = fresh->applyRig(parsed);
            expectEquals(result.error, juce::String());
            expect(result.slots[state::ampSlot] == state::SlotStatus::loaded, "the capture resolves from the store");
            for (size_t i = 0; i < ids::registry.size(); ++i)
                if (state::isRigParameter(i))
                    expectWithinAbsoluteError(getParameter(*fresh, ids::registry[i].id),
                                              getParameter(*source, ids::registry[i].id), tolerance(ids::registry[i]),
                                              ids::registry[i].id);
            expectEquals(fresh->getSlotReference(Slot::model).reference.sha256, rig.slots[state::ampSlot].sha256);
            expectWithinAbsoluteError(getParameter(*fresh, ids::input), 0.0f, 1.0e-4f, "the fresh instance's own trim");
        }

        beginTest("applyRig: the rig's Mode stands (no DI -> Split), a capture already playing keeps its fit");
        {
            const auto a2 = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
            auto source = makeProcessor();
            expectEquals(source->loadFile(Slot::model, a2), juce::String());
            setParameter(*source, ids::mode, (float) ids::modeDi);
            const auto rig = source->captureRig("A2 in DI");

            auto fresh = makeProcessor();
            expect(!fresh->hasHadCapture(), "precondition: a fresh instance would switch DI -> Split on a first load");
            fresh->applyRig(rig);
            expectEquals(juce::roundToInt(getParameter(*fresh, ids::mode)), ids::modeDi, "the rig's DI mode stays");
            expect(fresh->getSlotReference(Slot::model).status == state::SlotStatus::loaded);

            fresh->waitForAutoAlign();
            const int probes = fresh->getAlignProbeCount();
            expectGreaterThan(probes, 0, "precondition: the rig's capture was measured as a fresh load is");
            const auto before = fresh->getAlignTable();
            fresh->applyRig(rig);
            fresh->waitForAutoAlign();
            expectEquals(fresh->getAlignProbeCount(), probes, "the same capture again: no new measurement");
            expect(fresh->getAlignTable() == before, "the fit is kept");
        }

        beginTest("applyRig: a missing capture keeps the reference as a placeholder and the chain keeps playing");
        {
            state::Rig rig = factoryRig("studio-di");
            rig.slots[state::ampSlot] = { state::rigSources::tone3000, juce::String::repeatedString("ef", 32), "Gone.nam",
                                          "Gone" };
            auto processor = makeProcessor();
            const auto result = processor->applyRig(rig);
            expect(result.slots[state::ampSlot] == state::SlotStatus::missing);
            expect(result.error.contains("Gone"), "the message names the capture: " + result.error);
            const auto status = processor->getSlotStatus(Slot::model);
            expect(status.status == state::SlotStatus::missing, "the slot shows the missing placeholder");
            expectEquals(status.sha256, rig.slots[state::ampSlot].sha256, "with the rig's reference (Locate/Reconnect)");
            const auto out = render(*processor, steadyTone(0.5)).output;
            expectGreaterThan(rms(out, out.size() / 2), 0.01, "the chain keeps playing (DI)");
            expect(processor->captureRig("again").slots[state::ampSlot].sha256 == rig.slots[state::ampSlot].sha256,
                   "re-saving keeps the missing reference");
        }
    }

    // ---- Gapless, level-consistent switching -------------------------------------------------------------------------
    // dipFloorRms > 0 replaces the steady sound's quietest block as what no block may fall 6 dB below (a switch that
    // must pass through a quieter sound on the way, see the polarity case).
    void checkSwitch(const SwitchResult& r, const juce::String& label, double dipFloorRms = 0.0)
    {
        const double floor = dipFloorRms > 0.0 ? dipFloorRms : r.steadyRms;
        const float bound = 1.5f * r.referenceKink + kinkFloor;
        logMessage(label + ": switch kink " + juce::String(r.switchKink, 6) + " vs bound " + juce::String(bound, 6)
                   + " (unswitched " + juce::String(r.referenceKink, 6) + "), quietest block "
                   + juce::String(toDb(r.quietestBlock / r.steadyRms), 2) + " dB re the steady sound's quietest, settled "
                   + juce::String(r.settledDb, 3) + " dB vs a fresh instance, changes the sound by "
                   + juce::String(r.changeDb, 1) + " dB, " + juce::String(r.allocations) + " allocations"
                   + (dipFloorRms > 0.0 ? ", quietest block " + juce::String(toDb(r.quietestBlock / floor), 2)
                                              + " dB re the dip floor"
                                        : juce::String()));
        expect(r.finite, label + ": finite");
        expectLessThan(r.switchKink, bound, label + ": no click");
        expectGreaterThan(r.quietestBlock, 0.5 * floor, label + ": no silent block (no dip beyond 6 dB)");
        expectLessThan(std::abs(r.settledDb), 1.5, label + ": within 1.5 dB of a fresh instance");
        expectEquals(r.allocations, 0, label + ": no audio-thread allocations");
    }

    // Both tone phases: the switch at the start of the second part, and 7 blocks (448 samples) into it.
    void checkSwitchAtTwoPhases(const state::Rig& from, const state::Rig& to, const juce::String& label,
                                double inputGain = 1.0)
    {
        for (const size_t block : { (size_t) 0, (size_t) 7 })
            checkSwitch(switchRigs(from, to, { inputGain, block }), label + " (block " + juce::String((int) block) + ")");
    }

    // A switch whose case is that the sound changes: it must (a settled difference from the twin that stayed on `from`
    // within 20 dB of the sound itself), or the case can't fail on a missing fade. Checked at both tone phases.
    void checkAudibleSwitch(const state::Rig& from, const state::Rig& to, const juce::String& label,
                            double dipFloorRms = 0.0)
    {
        for (const size_t block : { (size_t) 0, (size_t) 7 })
        {
            const auto r = switchRigs(from, to, { 1.0, block });
            const auto at = label + " (block " + juce::String((int) block) + ")";
            expectGreaterThan(r.changeDb, -20.0, at + ": precondition: the switch changes the sound");
            checkSwitch(r, at, dipFloorRms);
        }
    }

    void switchTests()
    {
        beginTest("Switching between factory rigs: no click, no silent block, within 1.5 dB, allocation-free");
        {
            const auto& order = state::RigLibrary::factoryOrder();
            for (int i = 0; i < order.size(); ++i)
            {
                const auto& from = order[i];
                const auto& to = order[(i + 1) % order.size()];
                checkSwitch(switchRigs(factoryRig(from), factoryRig(to)), from + " -> " + to);
            }
            // Big jumps: DI starter <-> the wettest effect rigs.
            checkSwitch(switchRigs(factoryRig("di-starter"), factoryRig("growl-filter")), "di-starter -> growl-filter");
            checkSwitch(switchRigs(factoryRig("slap"), factoryRig("round-flats")), "slap -> round-flats");
        }

        const auto a2 = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam");
        beginTest("Switching to and from a rig with a capture (NAM example A2): gapless, within 1.5 dB, allocation-free");
        {
            auto source = makeProcessor();
            expectEquals(source->loadFile(Slot::model, a2), juce::String(), "precondition: A2 loads (and is stored)");
            const auto withCapture = source->captureRig("A2 split");
            expect(withCapture.slots[state::ampSlot].refersToModel(), "precondition: the rig references the capture");
            expectEquals(juce::roundToInt(withCapture.params[(size_t) ids::indexOf(ids::mode)]), ids::modeSplit,
                         "precondition: Split (both bands heard)");
            checkSwitchAtTwoPhases(factoryRig("studio-di"), withCapture, "studio-di -> A2 split");
            checkSwitchAtTwoPhases(withCapture, factoryRig("punchy-fingers"), "A2 split -> punchy-fingers");
            const auto louder = withParams(withCapture, { { ids::drive, 6.0f }, { ids::eqTreble, 4.0f } });
            checkSwitch(switchRigs(withCapture, louder), "A2 split -> A2 split, Drive +6 dB (same capture kept)");

            // Another capture: the slot crossfades, then Level lock and auto-align hand over to the new capture.
            const auto wavenet = juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("wavenet.nam");
            auto other = makeProcessor();
            expectEquals(other->loadFile(Slot::model, wavenet), juce::String(), "precondition: wavenet.nam loads");
            const auto otherCapture = other->captureRig("WaveNet split");
            expect(otherCapture.slots[state::ampSlot].sha256 != withCapture.slots[state::ampSlot].sha256,
                   "precondition: a different capture");
            checkSwitch(switchRigs(withCapture, otherCapture), "A2 split -> wavenet split (another capture)");
        }

        beginTest("Switching rigs that keep the capture but change how it plays: Mode, split, phase, Level lock");
        {
            auto source = makeProcessor();
            expectEquals(source->loadFile(Slot::model, a2), juce::String(), "precondition: A2 loads (and is stored)");
            const auto split = source->captureRig("A2 split");
            checkSwitchAtTwoPhases(split, withParams(split, { { ids::mode, (float) ids::modeAmp } }), "A2 Split -> Amp");
            checkSwitchAtTwoPhases(split, withParams(split, { { ids::mode, (float) ids::modeDi } }),
                                   "A2 Split -> DI (capture kept)");
            checkSwitch(switchRigs(withParams(split, { { ids::mode, (float) ids::modeAmp } }),
                                   withParams(split, { { ids::mode, (float) ids::modeBlend }, { ids::blend, 30.0f } })),
                        "A2 Amp -> Blend 30%");
            checkSwitch(switchRigs(split, withParams(split, { { ids::splitSlope, 0.0f } })), "A2 split LR4 -> LR2");
            // Polarity: forced to the opposite of what Auto (the fit) plays, so the amp band really flips (the fit
            // inverts A2's amp band, so forcing Inverted changed nothing). Fading a band into its own inverse passes
            // through no amp band at all half way (the 50 ms Align crossfade), so the dip is measured against the
            // clean band alone (Amp Level -inf): a dropped block is far quieter than that.
            auto fitted = playing(split);
            expect(fitted->getAlignTable().valid, "precondition: the capture is fitted");
            expect(fitted->getAlignTable().measured,
                   "precondition: the fit was measured, not the fallback a fit that ran out of time plays");
            const bool autoInverts = fitted->getAutoAlignment().invertAmp;
            const auto flipped = withParams(split, { { ids::alignPolarity, (float) (autoInverts ? ids::alignPolarityNormal
                                                                                                  : ids::alignPolarityInverted) } });
            const auto cleanOnly = render(*playing(withParams(split, { { ids::ampLevel, -37.0f } })), steadyTone(0.5)).output;
            const double cleanQuietest = minBlockRms(cleanOnly, cleanOnly.size() / 2, cleanOnly.size(), (size_t) blockSize);
            checkAudibleSwitch(split, flipped,
                               juce::String("A2 split, polarity Auto (") + (autoInverts ? "inverted" : "normal") + ") -> "
                                   + (autoInverts ? "Normal" : "Inverted"),
                               cleanQuietest);
            // Level lock: at Split, Blend 50 % its gain is 1 by definition, so it is switched where it has work to do.
            const double blendLockDb = toDb(fitted->getLevelLockGains().gainFor(engine::Mode::blend, 0.5f));
            logMessage("Level lock's gain at Blend 50 %: " + juce::String(blendLockDb, 2) + " dB");
            const auto blendMode = withParams(split, { { ids::mode, (float) ids::modeBlend }, { ids::blend, 50.0f } });
            expectGreaterThan(blendLockDb, 3.0, "precondition: Level lock raises Blend 50 % by 3 dB or more");
            checkAudibleSwitch(blendMode, withParams(blendMode, { { ids::levelLock, 0.0f } }),
                               "A2 Blend 50 %, Level lock on -> off");
        }

        beginTest("Switching rigs with a cab IR: loading one, swapping it, bypassing it, moving it");
        {
            const auto dir = scratchDir("cabs");
            auto source = makeProcessor();
            expectEquals(source->loadFile(Slot::ir, writeImpulseResponse(dir.getChildFile("dark.wav"), 600.0)),
                         juce::String(), "precondition: the first cab loads (and is stored)");
            const auto dark = withParams(source->captureRig("Dark cab"), { { ids::irEnabled, 1.0f } });
            expectEquals(source->loadFile(Slot::ir, writeImpulseResponse(dir.getChildFile("bright.wav"), 4000.0)),
                         juce::String(), "precondition: the second cab loads (and is stored)");
            const auto bright = withParams(source->captureRig("Bright cab"), { { ids::irEnabled, 1.0f } });
            expect(dark.slots[state::cabSlot].refersToModel() && bright.slots[state::cabSlot].refersToModel()
                       && dark.slots[state::cabSlot].sha256 != bright.slots[state::cabSlot].sha256,
                   "precondition: two different cabs referenced");
            checkSwitch(switchRigs(factoryRig("studio-di"), dark), "no cab -> dark cab");
            checkSwitchAtTwoPhases(dark, bright, "dark cab -> bright cab");
            checkSwitchAtTwoPhases(dark, withParams(dark, { { ids::irEnabled, 0.0f } }), "dark cab on -> Cab IR off (kept)");
            checkSwitch(switchRigs(withParams(dark, { { ids::irEnabled, 0.0f } }), dark), "Cab IR off -> on");

            source->clear(Slot::ir);
            expectEquals(source->loadFile(Slot::model, a2), juce::String());
            expectEquals(source->loadFile(Slot::ir, dir.getChildFile("dark.wav")), juce::String());
            const auto highBand = withParams(source->captureRig("A2 + cab"), { { ids::irEnabled, 1.0f } });
            checkSwitch(switchRigs(highBand, withParams(highBand, { { ids::cabPlacement, 1.0f } })),
                        "A2 + cab: High band -> Whole rig");
            checkSwitch(switchRigs(highBand, withParams(highBand, { { ids::irEnabled, 0.0f } })), "A2 + cab: Cab IR off");
            dir.deleteRecursively();
        }

        beginTest("Switching rigs that differ in Comp Auto Gain, the Limiter or the Sub HPF");
        {
            const auto comp = withParams(factoryRig("studio-di"),
                                         { { ids::compOn, 1.0f }, { ids::compAmount, 12.0f }, { ids::compAutoGain, 1.0f } });
            checkSwitchAtTwoPhases(comp, withParams(comp, { { ids::compAutoGain, 0.0f } }), "Comp Auto Gain on -> off");
            checkSwitch(switchRigs(withParams(comp, { { ids::compAutoGain, 0.0f } }), comp), "Comp Auto Gain off -> on");

            // Hot enough (about +0.7 dBFS peak) that the Limiter is reducing when it is switched.
            const auto limited = withParams(factoryRig("di-starter"), { { ids::limiterOn, 1.0f } });
            const auto unlimited = withParams(limited, { { ids::limiterOn, 0.0f } });
            checkSwitchAtTwoPhases(limited, unlimited, "Limiter on -> off (limiting)", 6.0);
            checkSwitch(switchRigs(unlimited, limited, { 6.0, 0 }), "Limiter off -> on (limiting)");

            checkSwitchAtTwoPhases(withParams(factoryRig("studio-di"), { { ids::subHpf, 0.0f } }),
                                   withParams(factoryRig("studio-di"), { { ids::subHpf, 3.0f } }), "Sub HPF 20 -> 35 Hz");
        }

        beginTest("Rigs applied from the message thread while another thread plays: no silent block, no click, allocation-free");
        {
            // applyRig writes the parameters one by one while the audio thread runs, so blocks see a rig half applied.
            auto source = makeProcessor();
            expectEquals(source->loadFile(Slot::model, a2), juce::String(), "precondition: A2 loads (and is stored)");
            const auto split = source->captureRig("A2 split");
            const std::vector<state::Rig> rigs { factoryRig("studio-di"), split, factoryRig("funk-filter"),
                                                 withParams(split, { { ids::mode, (float) ids::modeAmp } }),
                                                 factoryRig("punchy-fingers"), factoryRig("growl-filter") };
            // Each rig's own steady sound: its quietest 64-sample block and its largest kink.
            double quietest = 1.0e9;
            float steadyKink = 0.0f;
            for (const auto& rig : rigs)
            {
                auto p = playing(rig);
                const auto out = render(*p, steadyTone(0.5)).output;
                quietest = std::min(quietest, minBlockRms(out, out.size() / 2, out.size(), (size_t) blockSize));
                steadyKink = std::max(steadyKink, maxKink(out, out.size() / 2, out.size()));
            }

            auto processor = playing(rigs.front());
            render(*processor, steadyTone(0.5));
            const auto tone = steadyTone(0.2); // whole cycles: back-to-back parts are one continuous tone
            std::atomic<bool> stop { false };
            std::atomic<int> partsRendered { 0 };
            std::vector<float> output;
            int allocations = 0;
            std::thread audio([&] {
                while (!stop.load())
                {
                    const auto part = render(*processor, tone);
                    allocations += part.allocations;
                    output.insert(output.end(), part.output.begin(), part.output.end());
                    partsRendered.fetch_add(1);
                }
            });
            int applied = 0;
            const auto deadline = juce::Time::getMillisecondCounter() + 120000;
            while (applied < 18 && juce::Time::getMillisecondCounter() < deadline)
            {
                // At a different point of each part (the parts render much faster than real time).
                juce::Thread::sleep(1 + (applied * 7) % 11);
                processor->applyRig(rigs[(size_t) (applied + 1) % rigs.size()]);
                ++applied;
                const int seen = partsRendered.load();
                while (partsRendered.load() == seen && juce::Time::getMillisecondCounter() < deadline)
                    juce::Thread::sleep(1); // let audio play past this switch
            }
            stop = true;
            audio.join();

            expectEquals(applied, 18, "precondition: every switch happened while audio ran");
            // 2x (not 1.5x): a half-applied rig is a sound of its own, and the timing (so which ones play) varies per run.
            const float bound = 2.0f * steadyKink + kinkFloor;
            const float kink = maxKink(output, 2, output.size());
            const double quietestBlock = minBlockRms(output, 0, output.size(), (size_t) blockSize);
            logMessage("Cross-thread: " + juce::String(applied) + " switches over " + juce::String(output.size() / fs, 1)
                       + " s, largest kink " + juce::String(kink, 6) + " vs bound " + juce::String(bound, 6)
                       + ", quietest block " + juce::String(toDb(quietestBlock / quietest), 2)
                       + " dB re the quietest rig's own quietest");
            expect(allFinite(output), "finite");
            expectLessThan(kink, bound, "no click");
            // 12 dB here (6 dB between blocks): a crossfade between rigs whose bands partly cancel already dips 5.7 dB
            // (A2 Split -> DI), and a half-applied rig can dip a little further; a dropped block reads as silence.
            expectGreaterThan(quietestBlock, 0.25 * quietest, "no silent block (no dip beyond 12 dB)");
            expectEquals(allocations, 0, "no audio-thread allocations");
        }
    }

    // ---- Library -----------------------------------------------------------------------------------------------------
    void libraryTests()
    {
        beginTest("Library: user rigs listed after the factory rigs, by name; bad files skipped and reported");
        {
            const auto dir = scratchDir("library");
            state::RigLibrary library(dir);
            for (const auto* name : { "zebra", "Alpha", "mid 10", "mid 9" })
            {
                state::Rig rig;
                rig.name = name;
                expect(library.saveUserRig(rig).wasOk(), name);
            }
            dir.getChildFile("broken.json").replaceWithText("{ not json");
            dir.getChildFile("foreign.json").replaceWithText(R"({ "format": "other", "version": 1 })");
            dir.getChildFile("notes.txt").replaceWithText("ignored: not a rig file");
            const auto listed = library.list();
            const int factory = state::RigLibrary::factoryOrder().size();
            expectEquals((int) listed.size(), factory + 4);
            juce::StringArray names;
            for (size_t i = (size_t) factory; i < listed.size(); ++i)
            {
                expect(!listed[i].factory);
                names.add(listed[i].rig.name);
            }
            expectEquals(names.joinIntoString(","), juce::String("Alpha,mid 9,mid 10,zebra"), "natural, case-insensitive");
            expect(library.getSkippedFiles().contains("broken.json") && library.getSkippedFiles().contains("foreign.json"),
                   "skipped: " + library.getSkippedFiles().joinIntoString(", "));
            expectEquals(library.getSkippedFiles().size(), 2);
            dir.deleteRecursively();
        }

        beginTest("Library: hostile names stay inside the folder; unusable names are refused");
        {
            const auto dir = scratchDir("hostile");
            state::RigLibrary library(dir);
            const juce::StringArray hostile { "../../evil", "..\\..\\evil", "a/b\\c", "CON", "nul.txt", "C:\\x",
                                              "what?*<>|\"", "  spaced  ", "tab\tname",
                                              juce::String::repeatedString("long", 60) };
            for (const auto& name : hostile)
            {
                state::Rig rig;
                rig.name = name;
                juce::String id;
                const auto r = library.saveUserRig(rig, &id);
                expect(r.wasOk(), name + ": " + r.getErrorMessage());
                state::RigLibraryEntry entry;
                expect(library.find(id, entry), name + ": found again as " + id);
                expect(entry.file.getParentDirectory() == dir, name + ": written inside the folder");
                expectLessOrEqual(entry.file.getFileNameWithoutExtension().length(), state::RigLibrary::maxNameLength);
                expect(!entry.file.getFileNameWithoutExtension().equalsIgnoreCase("CON"), name + ": no device name");
            }
            for (const auto* unusable : { "", "   ", "...", "///", "\\\\" })
            {
                state::Rig rig;
                rig.name = unusable;
                expect(library.saveUserRig(rig).failed(), juce::String("refused: '") + unusable + "'");
            }
            state::RigLibraryEntry entry;
            expect(!library.find("user:../outside", entry), "an id can't name a path outside the folder");
            expect(!library.find("user:", entry));
            expect(!dir.getParentDirectory().getChildFile("evil.json").existsAsFile(), "nothing escaped");
            dir.deleteRecursively();
        }

        beginTest("Library: non-ASCII names are kept as typed, on every platform, and such files from elsewhere load");
        {
            const auto dir = scratchDir("unicode");
            state::RigLibrary library(dir);
            // "Bässe", "Café Bass" and a CJK Extension B ideograph (U+2000A, outside the 16-bit range: a 16-bit
            // classification would see U+000A, a line feed). Escaped, so this file's encoding can't matter.
            const juce::StringArray names { juce::String::fromUTF8("B\xc3\xa4sse"), juce::String::fromUTF8("Caf\xc3\xa9 Bass"),
                                            juce::String::fromUTF8("Bass \xf0\xa0\x80\x8a") };
            for (const auto& name : names)
            {
                state::Rig rig;
                rig.name = name;
                juce::String id;
                expect(library.saveUserRig(rig, &id).wasOk(), name);
                expectEquals(id, "user:" + name, "the id keeps the name as typed");
                state::RigLibraryEntry entry;
                expect(library.find(id, entry), name + ": found again");
                expectEquals(entry.rig.name, name, "the name keeps its letters");
                expectEquals(entry.file.getFileNameWithoutExtension(), name, "and so does the file");
            }
            // A rig file named on another computer is listed, not skipped as a bad file.
            const auto foreign = juce::String::fromUTF8("Gr\xc3\xbcn");
            state::Rig rig;
            rig.name = foreign;
            dir.getChildFile(foreign + ".json").replaceWithText(rig.toJson());
            const auto listed = library.list();
            expectEquals(library.getSkippedFiles().joinIntoString(", "), juce::String(), "nothing skipped");
            expect(std::any_of(listed.begin(), listed.end(), [&](const auto& e) { return e.rig.name == foreign; }),
                   "the copied-in rig is listed");
            dir.deleteRecursively();
        }

        beginTest("Library: saves are atomic (a failed write leaves the old rig); factory rigs can't be deleted");
        {
            const auto dir = scratchDir("atomic");
            state::RigLibrary library(dir);
            state::Rig rig;
            rig.name = "Keep";
            rig.description = "first";
            juce::String id;
            expect(library.saveUserRig(rig, &id).wasOk());
            rig.description = "second";
            library.beforeCommitForTesting = [](const juce::File&) { return false; };
            expect(library.saveUserRig(rig).failed(), "the simulated failure is reported");
            library.beforeCommitForTesting = nullptr;
            state::RigLibraryEntry entry;
            expect(library.find(id, entry));
            expectEquals(entry.rig.description, juce::String("first"), "the old rig is intact");
            expectEquals(dir.findChildFiles(juce::File::findFiles, false).size(), 1, "no temporary file left behind");

            expect(library.deleteRig(state::RigLibrary::diStarterId).failed(), "factory rigs can't be deleted");
            expect(library.find(state::RigLibrary::diStarterId, entry), "and are still there");
            expect(library.deleteRig("user:nothing-here").failed(), "unknown ids fail");
            expect(library.deleteRig(id).wasOk());
            expect(!library.find(id, entry), "deleted");
            dir.deleteRecursively();
        }
    }

    // ---- Current rig, modified marker, session -----------------------------------------------------------------------
    void currentRigTests()
    {
        beginTest("Current rig: loading shows its name, any rig parameter or slot change marks it modified");
        {
            testRunRigs.wipe();
            auto processor = makeProcessor();
            umbriel::ui::UiModel model(*processor);
            expectEquals(model.getCurrentRigId(), juce::String());
            expect(!model.isRigModified());
            expectEquals(model.loadRig("factory:studio-di"), juce::String());
            expectEquals(model.getCurrentRigName(), juce::String("Studio DI"));
            expect(!model.isRigModified(), "as loaded");

            setParameter(*processor, ids::input, 9.0f);
            expect(!model.isRigModified(), "a per-player parameter isn't part of the rig");
            setParameter(*processor, ids::eqTreble, -3.0f);
            expect(model.isRigModified(), "a rig parameter moved");
            setParameter(*processor, ids::eqTreble, 1.5f);
            expect(!model.isRigModified(), "moved back");
            const auto ir = juce::File(UMBRIEL_STATE_FIXTURES).getChildFile("cab-ir-512.wav");
            expectEquals(processor->loadFile(Slot::ir, ir), juce::String(), "precondition: a cab loads");
            expect(model.isRigModified(), "a slot changed");
            processor->clear(Slot::ir);
            expect(!model.isRigModified(), "cleared again");

            expect(model.loadRig("factory:no-such-rig").isNotEmpty(), "unknown ids report an error");
            expectEquals(model.getCurrentRigName(), juce::String("Studio DI"), "and change nothing");
        }

        beginTest("Current rig: saving as a user rig, overwrite, delete; the session remembers the rig");
        {
            testRunRigs.wipe();
            auto processor = makeProcessor();
            umbriel::ui::UiModel model(*processor);
            expectEquals(model.loadRig("factory:slap"), juce::String());
            setParameter(*processor, ids::eqTreble, 6.0f);
            expect(model.isRigModified());
            expect(!model.userRigExists("My Slap"));
            juce::String id;
            expectEquals(model.saveCurrentAsRig("My Slap", &id), juce::String());
            expectEquals(id, juce::String("user:My Slap"));
            expectEquals(model.getCurrentRigId(), id);
            expect(!model.isRigModified(), "saved: not modified");
            expect(model.userRigExists("My Slap"));
            expect(model.saveCurrentAsRig("   ").isNotEmpty(), "a name is needed");

            const auto rigs = model.listRigs();
            expect(!rigs.empty() && !rigs.back().factory && rigs.back().id == id, "user rigs after the factory ones");
            expect(!rigs.back().needsCapture, "DSP-only");

            // The session keeps the current rig.
            juce::MemoryBlock blob;
            processor->getStateInformation(blob);
            auto restored = makeProcessor();
            restored->setStateInformation(blob.getData(), (int) blob.getSize());
            expectEquals(restored->getCurrentRigId(), id);
            expectEquals(restored->getCurrentRigName(), juce::String("My Slap"));
            expect(!restored->isRigModified(), "restored as saved");
            auto plain = makeProcessor();
            juce::MemoryBlock plainBlob;
            plain->getStateInformation(plainBlob);
            restored->setStateInformation(plainBlob.getData(), (int) plainBlob.getSize());
            expectEquals(restored->getCurrentRigId(), juce::String(), "a session without a rig clears it");

            // Overwrite (the header confirms first), then delete.
            setParameter(*processor, ids::eqTreble, -2.0f);
            expectEquals(model.saveCurrentAsRig("My Slap"), juce::String());
            state::RigLibraryEntry entry;
            expect(processor->getRigLibrary().find(id, entry));
            expectWithinAbsoluteError(entry.rig.params[(size_t) ids::indexOf(ids::eqTreble)], -2.0f, 0.06f, "overwritten");
            expect(model.deleteRig("factory:slap").isNotEmpty(), "factory rigs can't be deleted");
            expectEquals(model.deleteRig(id), juce::String());
            expectEquals(model.getCurrentRigId(), juce::String(), "deleting the current rig clears it");
            expect(!model.userRigExists("My Slap"));
        }
    }

    // ---- Header and browser ------------------------------------------------------------------------------------------
    void headerTests()
    {
        beginTest("Header: < > step through the library and wrap; the name shows the rig and its modified marker");
        {
            testRunRigs.wipe();
            auto processor = makeProcessor();
            umbriel::ui::UiModel model(*processor);
            umbriel::ui::HeaderBar header(model);
            header.setBounds(0, 0, 1210, umbriel::ui::HeaderBar::height);
            expectEquals(header.getRigNameButton().getButtonText(), juce::String("No rig"));
            for (auto* button : { &header.getRigPrevButton(), &header.getRigNextButton(), &header.getRigSaveButton(),
                                  &header.getRigNameButton() })
            {
                expect(button->isEnabled(), "live, not a placeholder");
                expect(button->getTitle().isNotEmpty(), "accessible name");
            }

            const auto rigs = model.listRigs();
            expectGreaterThan((int) rigs.size(), 1, "precondition: rigs to step through");
            header.getRigNextButton().onClick();
            expectEquals(model.getCurrentRigId(), rigs.front().id, "> from no rig: the first rig");
            expectEquals(header.getRigNameButton().getButtonText(), rigs.front().name);
            header.getRigPrevButton().onClick();
            expectEquals(model.getCurrentRigId(), rigs.back().id, "< from the first rig wraps to the last");
            header.getRigNextButton().onClick();
            expectEquals(model.getCurrentRigId(), rigs.front().id, "> from the last wraps to the first");
            header.getRigNextButton().onClick();
            expectEquals(model.getCurrentRigId(), rigs[1].id);

            // A screen reader reads the title (JUCE ignores the button text once a title is set).
            const auto title = [&] { return header.getRigNameButton().getTitle(); };
            expect(title().contains(rigs[1].name) && !title().contains("modified"), "accessible: the rig's name: " + title());
            setParameter(*processor, ids::compAmount, 15.0f);
            header.refresh(true);
            expectEquals(header.getRigNameButton().getButtonText(), rigs[1].name + " *", "modified marker");
            expect(title().contains(rigs[1].name) && title().contains("modified"), "accessible: modified: " + title());
            expectEquals(header.saveRigNamed("Header Save"), juce::String());
            expectEquals(header.getRigNameButton().getButtonText(), juce::String("Header Save"), "saved: no marker");
            expect(title().contains("Header Save") && !title().contains("modified"), "accessible: saved: " + title());

            // Safe DI is the player's emergency bypass: stepping rigs leaves it engaged, and a rig never saves it.
            setParameter(*processor, ids::safeDi, 1.0f);
            header.getRigNextButton().onClick();
            header.getRigPrevButton().onClick();
            expectEquals(getParameter(*processor, ids::safeDi), 1.0f, "Safe DI stays engaged across rig steps");
            expect(!model.isRigModified(), "Safe DI isn't a rig change");
            expectEquals(processor->captureRig("in Safe DI").params[(size_t) ids::indexOf(ids::safeDi)], 0.0f,
                         "a rig saved in Safe DI doesn't carry it");
        }

        beginTest("Rig browser: factory and user sections, loading a rig, deleting a user rig");
        {
            testRunRigs.wipe();
            auto processor = makeProcessor();
            umbriel::ui::UiModel model(*processor);
            expectEquals(model.saveCurrentAsRig("Browser Rig"), juce::String());
            umbriel::ui::RigBrowser browser(model);
            expectEquals(browser.getNumRigs(), state::RigLibrary::factoryOrder().size() + 1);
            expect(browser.findLoadButton("factory:funk-filter") != nullptr);
            expect(browser.findDeleteButton("factory:funk-filter") == nullptr, "no Delete on factory rigs");
            expect(browser.findDeleteButton("user:Browser Rig") != nullptr, "Delete on user rigs");
            juce::String loadedMessage = "not called";
            browser.onRigLoaded = [&](const juce::String& m) { loadedMessage = m; };
            expectEquals(browser.loadRig("factory:funk-filter"), juce::String());
            expectEquals(loadedMessage, juce::String(), "told the header");
            expectEquals(model.getCurrentRigId(), juce::String("factory:funk-filter"));
            expect(getParameter(*processor, ids::envOn) > 0.5f, "the rig plays");
            const auto* current = browser.findLoadButton("factory:funk-filter");
            const auto* other = browser.findLoadButton("factory:studio-di");
            expect(current != nullptr && current->getTitle().contains("current rig"),
                   "accessible: the current rig is announced as such");
            expect(other != nullptr && !other->getTitle().contains("current rig"), "and only that one");
            expectEquals(browser.deleteRig("user:Browser Rig"), juce::String());
            expectEquals(browser.getNumRigs(), state::RigLibrary::factoryOrder().size());
        }
    }
};

static RigTests rigTests;
