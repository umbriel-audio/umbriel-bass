// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Model robustness (N15): NamModel::load against damaged and hostile files. Category "ModelRobustness".
// Hand-written fixtures live in Tests/fixtures/models/ (see the README there); the fuzz corpus is generated here,
// deterministically, by mutating NAM Core's example models.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "NamModel.h"
#include "PluginProcessor.h"
#include "TestDsp.h"
#include "json.hpp"

namespace
{
using Slot = UmbrielProcessor::Slot;
using json = nlohmann::json;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File fixtures { UMBRIEL_MODEL_FIXTURES };

const juce::File& scratchDirectory()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-robustness-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

// Debug NAM is far slower; either budget is orders of magnitude above a healthy load.
#if JUCE_DEBUG
constexpr double caseTimeLimitSeconds = 60.0;
#else
constexpr double caseTimeLimitSeconds = 15.0;
#endif

struct Outcome
{
    std::unique_ptr<NamModel> model;
    juce::String error; // the LoadError message
    juce::String unexpected; // any other exception: a bug
    double seconds = 0.0;
};

// Loads on a worker thread so a hang is reported (and the run stopped) instead of blocking the suite forever.
Outcome timedLoad(const juce::File& file)
{
    auto promise = std::make_shared<std::promise<Outcome>>();
    auto future = promise->get_future();
    std::thread worker([promise, file]
    {
        Outcome outcome;
        const auto start = std::chrono::steady_clock::now();
        try
        {
            outcome.model = NamModel::load(file);
        }
        catch (const NamModel::LoadError& e)
        {
            outcome.error = e.what();
        }
        catch (const std::exception& e)
        {
            outcome.unexpected = juce::String("exception escaped load(): ") + e.what();
        }
        catch (...)
        {
            outcome.unexpected = "non-standard exception escaped load()";
        }
        outcome.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        promise->set_value(std::move(outcome));
    });
    if (future.wait_for(std::chrono::duration<double>(caseTimeLimitSeconds)) != std::future_status::ready)
    {
        std::cerr << "FAIL: loading " << file.getFileName() << " hung for more than " << caseTimeLimitSeconds << " s\n";
        std::_Exit(3); // the worker can't be stopped; a hung load must fail the run, not stall it
    }
    worker.join();
    return future.get();
}

// A player sees this message, prefixed with the file name: plain words, no paths, no parser internals.
bool isReadable(const juce::String& message)
{
    if (message.isEmpty() || message.length() > 200)
        return false;
    if (!(message.startsWith("This ") || message.startsWith("The ")))
        return false;
    for (const auto c : message)
        if (c < 32 || c > 126)
            return false;
    return !message.containsChar('[') && !message.containsIgnoreCase("nlohmann") && !message.containsIgnoreCase("json.exception")
           && !message.contains(scratchDirectory().getFullPathName()) && !message.contains(exampleModels.getFullPathName());
}

// Independent of the loader's own render: what an accepted model does with a full second of bass at the engine rate.
// Returns an empty string if the output is finite and its peak is at most 60 dB above the input's.
juce::String checkAcceptedModel(NamModel& model)
{
    constexpr double rate = 48000.0;
    constexpr int blockSize = 512;
    model.prepare(rate, blockSize);
    std::vector<float> in((size_t) blockSize), out((size_t) blockSize);
    double peak = 0.0;
    for (int block = 0; block < (int) rate / blockSize; ++block)
    {
        for (int i = 0; i < blockSize; ++i)
        {
            const double t = (block * blockSize + i) / rate;
            in[(size_t) i] = (float) (0.25 * std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * t));
        }
        model.process(in.data(), out.data(), blockSize);
        for (const float y : out)
        {
            if (!std::isfinite(y))
                return "non-finite output";
            peak = std::max(peak, (double) std::abs(y));
        }
    }
    if (peak > 0.25 * 1000.0)
        return "output peak " + juce::String(peak) + " is more than 60 dB above the input";
    return {};
}

juce::File writeCase(const juce::String& name, const juce::MemoryBlock& bytes)
{
    auto file = scratchDirectory().getChildFile(name);
    if (bytes.isEmpty())
    {
        // replaceWithData() deletes the file when given no bytes.
        file.deleteFile();
        file.create();
    }
    else
        file.replaceWithData(bytes.getData(), bytes.getSize());
    return file;
}

juce::MemoryBlock fromString(const std::string& text) { return juce::MemoryBlock(text.data(), text.size()); }

std::string readText(const juce::File& file)
{
    juce::MemoryBlock block;
    file.loadFileAsData(block);
    return std::string(static_cast<const char*>(block.getData()), block.getSize());
}

// A RIFF/WAVE file; format 3 = float32, 1 = PCM16.
juce::MemoryBlock makeWav(int sampleRate, int channels, int frames, int format, const std::function<float(int)>& sample)
{
    const int bytesPerSample = format == 3 ? 4 : 2;
    const int dataBytes = frames * channels * bytesPerSample;
    juce::MemoryOutputStream out;
    out.write("RIFF", 4);
    out.writeInt(36 + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    out.writeInt(16);
    out.writeShort((short) format);
    out.writeShort((short) channels);
    out.writeInt(sampleRate);
    out.writeInt(sampleRate * channels * bytesPerSample);
    out.writeShort((short) (channels * bytesPerSample));
    out.writeShort((short) (bytesPerSample * 8));
    out.write("data", 4);
    out.writeInt(dataBytes);
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c)
        {
            if (format == 3)
                out.writeFloat(sample(i));
            else
                out.writeShort((short) juce::jlimit(-32768.0f, 32767.0f, sample(i) * 32767.0f));
        }
    return out.getMemoryBlock();
}

float decayingIr(int i) { return (float) (std::exp(-i / 40.0) * std::cos(i * 0.07)) * 0.2f; }

struct FuzzCase
{
    juce::String name;
    juce::MemoryBlock bytes;
    bool mustLoad = false;
};

// Deterministic: the same seed gives byte-identical cases on every platform (juce::Random is portable).
class Fuzzer
{
public:
    explicit Fuzzer(juce::int64 seed) : random(seed) {}

    std::vector<FuzzCase> generate()
    {
        std::vector<FuzzCase> cases;
        const juce::StringArray bases { "wavenet.nam", "lstm.nam", "slimmable_container.nam", "wavenet_condition_dsp.nam",
                                        "wavenet_a2_feature_test.nam", "slimmable_wavenet.nam" };
        for (const auto& baseName : bases)
            mutateAll(baseName, readText(exampleModels.getChildFile(baseName)), 3, cases);
        mutateAll("tiny-wavenet.nam", readText(fixtures.getChildFile("tiny-wavenet.nam")), 2, cases);
        // The real A2 capture: fewer variants, since each accepted one renders two large networks.
        mutateAll("A2.nam", readText(exampleModels.getChildFile("A2.nam")), 1, cases);

        // Whole-file cases.
        cases.push_back({ "empty.nam", {} });
        for (int i = 0; i < 4; ++i)
        {
            juce::MemoryBlock garbage((size_t) random.nextInt({ 1, 4096 }));
            random.fillBitsRandomly(garbage.getData(), garbage.getSize());
            cases.push_back({ "garbage-" + juce::String(i) + ".nam", garbage });
        }
        const auto tiny = readText(fixtures.getChildFile("tiny-wavenet.nam"));
        for (const int depth : { 10, 63, 65, 1000, 200000 })
            cases.push_back({ "wrapped-" + juce::String(depth) + ".nam",
                              fromString(std::string((size_t) depth, '[') + tiny + std::string((size_t) depth, ']')) });
        {
            // 2 million weights, about 4 MB: under the file cap, over the weight cap.
            std::string huge = "{\"version\":\"0.5.0\",\"architecture\":\"Linear\",\"config\":{\"receptive_field\":"
                               "2000000,\"bias\":false},\"weights\":[";
            for (int i = 0; i < 2000000; ++i)
                huge += i == 0 ? "0" : ",0";
            cases.push_back({ "huge-array.nam", fromString(huge + "]}") });
            // Over the file-size cap.
            cases.push_back({ "huge-file.nam", fromString(tiny + std::string(17 * 1024 * 1024, ' ')) });
        }

        addWavCases(cases);
        return cases;
    }

private:
    juce::Random random;

    int pick(int n) { return random.nextInt(n); }

    template <typename T>
    const T& pickFrom(const std::vector<T>& options)
    {
        return options[(size_t) pick((int) options.size())];
    }

    // Every member and array element outside weight arrays (plus each "weights" array itself), as JSON pointers.
    static void collectPointers(const json& node, const json::json_pointer& at, std::vector<json::json_pointer>& out)
    {
        if (node.is_object())
            for (const auto& [key, child] : node.items())
            {
                out.push_back(at / key);
                if (key != "weights")
                    collectPointers(child, at / key, out);
            }
        else if (node.is_array())
            for (size_t i = 0; i < node.size(); ++i)
            {
                out.push_back(at / i);
                collectPointers(node[i], at / i, out);
            }
    }

    static std::vector<json::json_pointer> allWeightArrays(const json& doc)
    {
        std::vector<json::json_pointer> all, weights;
        collectPointers(doc, json::json_pointer(), all);
        for (const auto& p : all)
            if (!p.empty() && p.back() == "weights" && doc.at(p).is_array() && !doc.at(p).empty())
                weights.push_back(p);
        return weights;
    }

    void mutateAll(const juce::String& baseName, const std::string& text, int variants, std::vector<FuzzCase>& cases)
    {
        const auto base = baseName.upToLastOccurrenceOf(".", false, false);
        int index = 0;
        const auto add = [&](const juce::String& kind, const std::string& bytes)
        { cases.push_back({ base + "-" + kind + "-" + juce::String(index++) + ".nam", fromString(bytes) }); };
        cases.push_back({ base + "-original.nam", fromString(text), true });

        const auto doc = json::parse(text);
        std::vector<json::json_pointer> pointers;
        collectPointers(doc, json::json_pointer(), pointers);
        const auto weightArrays = allWeightArrays(doc);
        const std::vector<std::string> sizeKeys { "channels", "kernel_size", "head_size", "num_layers", "hidden_size",
                                                  "bottleneck", "input_size", "condition_size", "dilations",
                                                  "kernel_sizes", "out_channels", "groups_input" };
        std::vector<json::json_pointer> sizePointers;
        for (const auto& p : pointers)
        {
            const auto parent = p.parent_pointer();
            const auto key = !p.empty() && doc.at(parent).is_object() ? p.back()
                             : (!parent.empty() ? parent.back() : std::string());
            if (std::find(sizeKeys.begin(), sizeKeys.end(), key) != sizeKeys.end() && doc.at(p).is_number())
                sizePointers.push_back(p);
        }
        std::vector<json::json_pointer> activationPointers, slopePointers;
        for (const auto& p : pointers)
        {
            if (p.empty() || !doc.at(p.parent_pointer()).is_object())
                continue;
            if ((p.back() == "activation" || p.back() == "secondary_activation") && !doc.at(p).is_null())
                activationPointers.push_back(p);
            if (p.back() == "negative_slopes" && doc.at(p).is_array() && !doc.at(p).empty())
                slopePointers.push_back(p);
        }

        for (int v = 0; v < variants; ++v)
        {
            // Text damage.
            add("truncated", text.substr(0, (size_t) random.nextInt({ 1, (int) text.size() })));
            {
                auto flipped = text;
                for (int f = 0, flips = random.nextInt({ 1, 9 }); f < flips; ++f)
                    flipped[(size_t) pick((int) flipped.size())] ^= (char) (1 << pick(8));
                add("bitflip", flipped);
            }

            // Structure.
            {
                auto mutated = doc;
                const auto& p = pickFrom(pointers);
                mutated.at(p.parent_pointer()).is_object() ? (void) mutated.at(p.parent_pointer()).erase(p.back())
                                                           : (void) mutated.at(p.parent_pointer()).erase((size_t) std::stoul(p.back()));
                add("deletekey", mutated.dump());
            }
            {
                // Duplicate keys: nlohmann keeps the last one, so a trailing duplicate overrides the original.
                const std::vector<std::string> duplicates { ",\"architecture\":\"LSTM\"", ",\"config\":{}",
                                                            ",\"weights\":[1,2,3]", ",\"version\":\"0.5.0\"" };
                auto duplicated = text;
                const auto close = duplicated.find_last_of('}');
                duplicated.insert(close, pickFrom(duplicates));
                add("dupkey", duplicated);
            }
            {
                auto mutated = doc;
                const std::vector<json> replacements { "text", json::array(), json::object(), nullptr, true, 1.5, -1, 0,
                                                       1.0e9, json::array({ 1, 2, 3 }) };
                mutated.at(pickFrom(pointers)) = pickFrom(replacements);
                add("wrongtype", mutated.dump());
            }
            if (!sizePointers.empty())
            {
                auto mutated = doc;
                const std::vector<json> sizes { 0, -1, 2, 3.5, 1.0e9, 129, 100000, 64, 4096, 1.0e300 };
                mutated.at(pickFrom(sizePointers)) = pickFrom(sizes);
                add("size", mutated.dump());
            }

            // Activation parameters: per-channel PReLU slopes, which NAM indexes by channel unchecked.
            if (!activationPointers.empty())
            {
                auto mutated = doc;
                auto slopes = json::array();
                for (int n = pick(4); n > 0; --n)
                    slopes.push_back(0.05);
                mutated.at(pickFrom(activationPointers)) = { { "type", "PReLU" }, { "negative_slopes", slopes } };
                add("prelu", mutated.dump());
            }
            if (!slopePointers.empty())
            {
                auto mutated = doc;
                auto& slopes = mutated.at(pickFrom(slopePointers));
                const int mode = pick(3);
                if (mode == 0)
                    slopes = json::array();
                else if (mode == 1)
                    slopes.erase(slopes.end() - 1);
                else
                    slopes.push_back(0.05);
                add("slopes", mutated.dump());
            }

            // Weights.
            if (!weightArrays.empty())
            {
                const auto& w = pickFrom(weightArrays);
                const auto count = doc.at(w).size();
                {
                    auto mutated = doc;
                    auto& array = mutated.at(w);
                    const auto remove = (size_t) random.nextInt({ 1, (int) std::max<size_t>(2, count / 2) });
                    array.erase(array.end() - (std::ptrdiff_t) std::min(remove, array.size()), array.end());
                    add("shortweights", mutated.dump());
                }
                {
                    auto mutated = doc;
                    for (int extra = random.nextInt({ 1, 4 }); extra > 0; --extra)
                        mutated.at(w).push_back(0.25);
                    add("extraweights", mutated.dump());
                }
                {
                    // Non-finite and out-of-range values can only be written as text.
                    auto mutated = doc;
                    mutated.at(w).at((size_t) pick((int) count)) = 12345.678;
                    auto dumped = mutated.dump();
                    const std::vector<std::string> values { "1e999", "-1e999", "NaN", "Infinity", "3.5e38", "1e30" };
                    dumped.replace(dumped.find("12345.678"), 9, pickFrom(values));
                    add("badweight", dumped);
                }
                {
                    // Finite but exploding: only the render can tell.
                    auto mutated = doc;
                    const double scale = pickFrom(std::vector<double> { 1.0e6, 1.0e12, 1.0e20, 0.0 });
                    for (auto& value : mutated.at(w))
                        value = value.get<double>() * scale;
                    add("scaledweights", mutated.dump());
                }
            }

            // Top-level fields.
            {
                auto mutated = doc;
                const std::vector<json> names { "WaveNeet", "", "wavenet", 42, "Linear", "LSTM", "ConvNet", "SlimmableContainer",
                                                "Sequential", "Transformer" };
                mutated["architecture"] = pickFrom(names);
                add("arch", mutated.dump());
            }
            {
                auto mutated = doc;
                const std::vector<json> versions { "9.9.9", "0.4.0", "abc", "", "0.7.0", "99999999999999999999.0.0", 5 };
                mutated["version"] = pickFrom(versions);
                add("version", mutated.dump());
            }
            {
                auto mutated = doc;
                const std::vector<json> rates { 0, -5, 1.0e12, "x", 44100, 1, 96000, nullptr };
                mutated["sample_rate"] = pickFrom(rates);
                add("rate", mutated.dump());
            }
            {
                auto mutated = doc;
                const std::vector<json> loudness { 1.0e308, "x", -1000, nullptr, -18.0 };
                mutated["metadata"]["loudness"] = pickFrom(loudness);
                add("loudness", mutated.dump());
            }
            if (doc["architecture"] == "SlimmableContainer")
            {
                auto mutated = doc;
                auto& submodels = mutated["config"]["submodels"];
                const int mode = pick(3);
                if (mode == 0)
                    submodels = json::array();
                else if (mode == 1)
                    while (submodels.size() < 20)
                        submodels.push_back(submodels[0]);
                else
                    std::reverse(submodels.begin(), submodels.end());
                add("container", mutated.dump());
            }
        }
    }

    void addWavCases(std::vector<FuzzCase>& cases)
    {
        const auto nanAt = [](int at) { return [at](int i) { return i == at ? std::numeric_limits<float>::quiet_NaN() : decayingIr(i); }; };
        cases.push_back({ "ir-mono-48k.wav", makeWav(48000, 1, 2048, 3, decayingIr), true });
        cases.push_back({ "ir-stereo-44k.wav", makeWav(44100, 2, 2048, 3, decayingIr), true });
        cases.push_back({ "ir-pcm16-96k.wav", makeWav(96000, 1, 4096, 1, decayingIr), true });
        cases.push_back({ "ir-nan.wav", makeWav(48000, 1, 512, 3, nanAt(random.nextInt(512))) });
        cases.push_back({ "ir-inf.wav", makeWav(48000, 1, 512, 3, [](int i) { return i == 7 ? std::numeric_limits<float>::infinity() : decayingIr(i); }) });
        cases.push_back({ "ir-silent.wav", makeWav(48000, 1, 512, 3, [](int) { return 0.0f; }) });
        cases.push_back({ "ir-loud.wav", makeWav(48000, 1, 512, 3, [](int) { return 1000.0f; }) });
        cases.push_back({ "ir-rate-1000.wav", makeWav(1000, 1, 512, 3, decayingIr) });
        cases.push_back({ "ir-rate-10M.wav", makeWav(10000000, 1, 512, 3, decayingIr) });
        cases.push_back({ "ir-rate-0.wav", makeWav(0, 1, 512, 3, decayingIr) });
        cases.push_back({ "ir-3-channels.wav", makeWav(48000, 3, 512, 3, decayingIr) });
        cases.push_back({ "ir-10-seconds.wav", makeWav(48000, 1, 480000, 3, decayingIr) });
        {
            auto truncated = makeWav(48000, 1, 4096, 3, decayingIr);
            truncated.setSize(truncated.getSize() / 2);
            cases.push_back({ "ir-truncated.wav", truncated });
        }
        {
            auto flipped = makeWav(48000, 1, 1024, 3, decayingIr);
            for (int f = 0; f < 8; ++f)
                static_cast<char*>(flipped.getData())[pick(44)] ^= (char) (1 << pick(8));
            cases.push_back({ "ir-bitflip-header.wav", flipped });
        }
        cases.push_back({ "ir-header-only.wav", makeWav(48000, 1, 0, 3, decayingIr) });
        juce::MemoryBlock garbage(3000);
        random.fillBitsRandomly(garbage.getData(), garbage.getSize());
        cases.push_back({ "ir-garbage.wav", garbage });
    }
};

juce::String digest(const std::vector<FuzzCase>& cases)
{
    // FNV-1a over every case's name and bytes.
    juce::uint64 hash = 14695981039346656037ull;
    const auto add = [&hash](const void* data, size_t size)
    {
        for (size_t i = 0; i < size; ++i)
            hash = (hash ^ static_cast<const juce::uint8*>(data)[i]) * 1099511628211ull;
    };
    for (const auto& c : cases)
    {
        add(c.name.toRawUTF8(), c.name.getNumBytesAsUTF8());
        add(c.bytes.getData(), c.bytes.getSize());
    }
    return juce::String::toHexString((juce::int64) hash);
}

// The processor's output for one block of a 55 Hz sine through whatever is loaded.
double processorPeak(UmbrielProcessor& processor, bool& finite)
{
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    double peak = 0.0;
    finite = true;
    for (int block = 0; block < 20; ++block)
    {
        buffer.clear();
        for (int i = 0; i < 512; ++i)
            buffer.setSample(0, i, 0.25f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * (block * 512 + i) / 48000.0));
        processor.processBlock(buffer, midi);
        for (int i = 0; i < 512; ++i)
        {
            finite = finite && std::isfinite(buffer.getSample(0, i));
            peak = std::max(peak, (double) std::abs(buffer.getSample(0, i)));
        }
    }
    return peak;
}
} // namespace

class ModelRobustnessTests : public juce::UnitTest
{
public:
    ModelRobustnessTests() : juce::UnitTest("Model robustness (hardened loading, fuzz corpus)", "ModelRobustness") {}

    void runTest() override
    {
        beginTest("Every example model loads and passes validation");
        {
            for (const auto& file : exampleModels.findChildFiles(juce::File::findFiles, false, "*.nam"))
            {
                const auto outcome = timedLoad(file);
                expect(outcome.model != nullptr, file.getFileName() + ": " + outcome.error + outcome.unexpected);
                logMessage("  " + file.getFileName() + " loads in " + juce::String(outcome.seconds * 1000.0, 1) + " ms");
            }
        }

        beginTest("Hand-written fixtures: each loads or is rejected with its readable error");
        {
            // Expected message fragment; empty means it must load.
            const std::vector<std::pair<const char*, const char*>> expectations {
                { "tiny-wavenet.nam", "" },
                { "truncated-weights.nam", "This capture's file is damaged (truncated weights)" },
                { "extra-weights.nam", "This capture's file is damaged (unexpected extra weights)" },
                { "infinite-weight.nam", "This capture's file is damaged (a number in it is out of range)" },
                { "out-of-range-weight.nam", "This capture's file is damaged (weights are out of range)" },
                { "exploding-output.nam", "This capture failed its test render (its output is" },
                { "overflowing-output.nam", "This capture failed its test render (its output contains NaN or infinity)" },
                { "silent-output.nam", "This capture failed its test render (its output is silent)" },
                { "unsupported-architecture.nam", "This capture uses an unsupported architecture (\"Transformer\")" },
                { "unsupported-version.nam", "This capture's file format (version 9.0.0) isn't supported" },
                { "zero-groups.nam", "This capture's file is damaged (invalid \"groups_input\")" },
                { "huge-channels.nam", "This capture is larger than Umbriel Bass supports (channels 100000" },
                { "wrong-type.nam", "This capture's file is damaged (invalid \"channels\")" },
                { "mismatched-sizes.nam", "This capture's file is damaged (its layer sizes don't fit together)" },
                { "missing-dilations.nam", "This capture's file is damaged (a layer array without \"dilations\")" },
                { "missing-activation.nam", "This capture uses an unsupported activation function" },
                { "cut-short.nam", "This capture's file is damaged (the file is cut short)" },
                { "not-json.nam", "This capture's file is damaged (it isn't valid JSON)" },
                { "empty.nam", "The file is empty" },
                { "deeply-nested.nam", "This capture's file is damaged (its settings are nested too deeply)" },
                { "prelu-slopes.nam", "" },
                { "prelu-empty-slopes.nam", "This capture's file is damaged (its activation slopes don't match its channels)" },
                { "prelu-wrong-slopes.nam", "This capture's file is damaged (its activation slopes don't match its channels)" },
                { "convnet.nam", "This capture uses an unsupported architecture (\"ConvNet\")" },
            };
            for (const auto& [name, expected] : expectations)
            {
                const auto file = fixtures.getChildFile(name);
                expect(file.existsAsFile(), juce::String("missing fixture ") + name);
                const auto outcome = timedLoad(file);
                expect(outcome.unexpected.isEmpty(), juce::String(name) + ": " + outcome.unexpected);
                if (juce::String(expected).isEmpty())
                {
                    expect(outcome.model != nullptr, juce::String(name) + " should load: " + outcome.error);
                    if (outcome.model != nullptr)
                        expectEquals(checkAcceptedModel(*outcome.model), juce::String(), name);
                    continue;
                }
                expect(outcome.model == nullptr, juce::String(name) + " should be rejected");
                expect(outcome.error.contains(expected), juce::String(name) + ": got \"" + outcome.error + "\"");
                expect(isReadable(outcome.error), juce::String(name) + ": not readable: " + outcome.error);
            }
        }

        beginTest("Validation render rejects NaN, silent and runaway output");
        {
            const auto render = [](float gain) -> juce::String
            {
                test_dsp::Gain dsp(48000.0, gain);
                try
                {
                    NamModel::validateRender(dsp);
                    return {};
                }
                catch (const NamModel::LoadError& e)
                {
                    return e.what();
                }
            };
            expectEquals(render(1.0f), juce::String(), "unity gain passes");
            expectEquals(render(0.002f), juce::String(), "-54 dB passes");
            expectEquals(render(50.0f), juce::String(), "+34 dB passes");
            expect(render(0.0005f).contains("silent"), "-66 dB is silent");
            expect(render(0.0f).contains("silent"), "zero is silent");
            expect(render(1000.0f).contains("dB louder than its input"), "+60 dB is rejected: " + render(1000.0f));
            expect(render(std::numeric_limits<float>::quiet_NaN()).contains("NaN or infinity"), "NaN is rejected");
            expect(render(std::numeric_limits<float>::infinity()).contains("NaN or infinity"), "infinity is rejected");
        }

        beginTest("Fuzz corpus: >= 200 deterministic cases; each loads and validates or is rejected readably");
        {
            constexpr juce::int64 seed = 0x15EED;
            const auto cases = Fuzzer(seed).generate();
            expectEquals(digest(Fuzzer(seed).generate()), digest(cases), "generator is deterministic");
            expectGreaterOrEqual((int) cases.size(), 200, "corpus size");
            const auto countOf = [&cases](const char* kind)
            {
                return (int) std::count_if(cases.begin(), cases.end(), [kind](const FuzzCase& c) { return c.name.contains(kind); });
            };
            expectGreaterOrEqual(countOf("-prelu-"), 10, "PReLU activation cases");
            expectGreaterOrEqual(countOf("-slopes-"), 3, "damaged per-channel slope cases");

            int loaded = 0, rejected = 0;
            double slowest = 0.0;
            juce::String slowestName;
            std::map<juce::String, int> reasons;
            for (const auto& fuzzCase : cases)
            {
                const auto file = writeCase(fuzzCase.name, fuzzCase.bytes);
                const auto outcome = timedLoad(file);
                file.deleteFile();
                if (outcome.seconds > slowest)
                {
                    slowest = outcome.seconds;
                    slowestName = fuzzCase.name;
                }
                expect(outcome.unexpected.isEmpty(), fuzzCase.name + ": " + outcome.unexpected);
                if (outcome.model != nullptr)
                {
                    ++loaded;
                    expectEquals(checkAcceptedModel(*outcome.model), juce::String(), fuzzCase.name + " was accepted but");
                    continue;
                }
                expect(!fuzzCase.mustLoad, fuzzCase.name + " should load: " + outcome.error);
                if (outcome.unexpected.isNotEmpty())
                    continue;
                ++rejected;
                expect(isReadable(outcome.error), fuzzCase.name + ": not readable: " + outcome.error);
                ++reasons[outcome.error.upToFirstOccurrenceOf("(", false, false).trim()];
            }
            logMessage("  " + juce::String((int) cases.size()) + " cases (digest " + digest(cases) + "): " + juce::String(loaded)
                       + " loaded and passed, " + juce::String(rejected) + " rejected; slowest " + slowestName + " "
                       + juce::String(slowest * 1000.0, 0) + " ms");
            for (const auto& [reason, count] : reasons)
                logMessage("    " + juce::String(count).paddedLeft(' ', 4) + "  " + reason);
            expectGreaterOrEqual(loaded, 10, "benign mutations and originals load");
            expectGreaterOrEqual(rejected, 150, "most mutations are rejected");
        }

        beginTest("A bad file loaded through the processor leaves the current model playing");
        {
            auto processor = std::make_unique<UmbrielProcessor>();
            processor->setRateAndBufferSizeDetails(48000.0, 512);
            processor->prepareToPlay(48000.0, 512);
            expectEquals(processor->loadFile(Slot::model, exampleModels.getChildFile("wavenet.nam")), juce::String());
            expectEquals(processor->loadFile(Slot::ir, writeCase("good-ir.wav", makeWav(48000, 1, 512, 3, decayingIr))),
                         juce::String());
            bool finite = true;
            processorPeak(*processor, finite); // past the crossfade and the note's onset
            const double before = processorPeak(*processor, finite);
            expect(before > 1.0e-3 && finite, "precondition: the model plays (peak " + juce::String(before) + ")");
            const auto modelDescription = processor->getDescription(Slot::model);
            const auto irDescription = processor->getDescription(Slot::ir);

            for (const char* name : { "truncated-weights.nam", "exploding-output.nam", "overflowing-output.nam",
                                      "deeply-nested.nam", "empty.nam", "not-json.nam", "unsupported-architecture.nam",
                                      "huge-channels.nam" })
            {
                const auto error = processor->loadFile(Slot::model, fixtures.getChildFile(name));
                expect(error.startsWith(juce::String(name) + ": This") || error.startsWith(juce::String(name) + ": The"),
                       juce::String(name) + ": " + error);
                expectEquals(processor->getDescription(Slot::model), modelDescription, name);
                const double after = processorPeak(*processor, finite);
                expect(finite && std::abs(after - before) < 0.1 * before,
                       juce::String(name) + ": still playing (peak " + juce::String(after) + " vs " + juce::String(before) + ")");
            }

            const auto nanIr = writeCase("nan-ir.wav", makeWav(48000, 1, 512, 3, [](int i) { return i == 3 ? std::numeric_limits<float>::quiet_NaN() : decayingIr(i); }));
            const auto error = processor->loadFile(Slot::ir, nanIr);
            expect(error.contains("This impulse response's file is damaged (samples are NaN or infinity)"), error);
            expectEquals(processor->getDescription(Slot::ir), irDescription);
            const double after = processorPeak(*processor, finite);
            expect(finite && std::abs(after - before) < 0.1 * before, "IR slot still playing");
        }

        scratchDirectory().deleteRecursively();
    }
};

static ModelRobustnessTests modelRobustnessTests;
