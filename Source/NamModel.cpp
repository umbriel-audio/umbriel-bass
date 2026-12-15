// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "NamModel.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <stdexcept>

#include "NAM/activations.h"
#include "NAM/container.h"
#include "NAM/get_dsp.h"
#include "NAM/wavenet/model.h"
#include "json.hpp"

// Loading is hardened against damaged and hostile files. NAM trusts its input: it reads weights through unchecked
// iterators (a short weights array reads past the end), divides by "groups" and by the length of a PReLU's slope list,
// sizes buffers from any integer and reads missing keys through const json (undefined behaviour without
// NamJsonAssert.h). So everything below runs before a
// file reaches NAM: size and depth caps, a walk of the settings with range checks, a non-finite weight scan and the
// expected weight count per architecture. After NAM has built the model, a validation render proves it makes sound.
namespace
{
using json = nlohmann::json;
using Limits = NamModel::Limits;
using LoadError = NamModel::LoadError;

[[noreturn]] void damaged(const std::string& why)
{
    throw LoadError("This capture's file is damaged (" + why + ")");
}

[[noreturn]] void tooLarge(const std::string& what)
{
    throw LoadError("This capture is larger than Umbriel Bass supports (" + what + ")");
}

// Text taken from a file, made safe to show: printable ASCII, and short.
std::string printable(const std::string& text)
{
    std::string out;
    for (const char c : text)
    {
        if (out.size() >= 40)
            return out + "...";
        out += (c >= 32 && c < 127) ? c : '?';
    }
    return out;
}

std::string number(double value)
{
    return std::abs(value) < 1.0e15 ? std::to_string((long long) value) : std::string("huge");
}

// nlohmann parses any depth, but copying the tree (which NAM does) recurses once per level.
void checkDepth(const std::string& text)
{
    int depth = 0;
    bool inString = false, escaped = false;
    for (const char c : text)
    {
        if (inString)
        {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                inString = false;
        }
        else if (c == '"')
            inString = true;
        else if (c == '{' || c == '[')
        {
            if (++depth > Limits::maxJsonDepth)
                damaged("its settings are nested too deeply");
        }
        else if (c == '}' || c == ']')
            --depth;
    }
}

// The settings NAM turns into sizes, counts and divisors, with their caps. Zero: not a size.
int sizeLimitFor(const std::string& key)
{
    if (key == "kernel_size" || key == "kernel_sizes")
        return Limits::maxKernelSize;
    if (key == "dilations" || key == "head_dilation")
        return Limits::maxDilation;
    if (key == "num_layers")
        return Limits::maxLayers;
    if (key == "receptive_field")
        return Limits::maxIrSamples;
    for (const char* sizeKey : { "channels", "bottleneck", "input_size", "condition_size", "head_size", "hidden_size",
                                 "in_channels", "out_channels", "groups", "groups_input", "groups_input_mixin",
                                 "allowed_channels" })
        if (key == sizeKey)
            return Limits::maxChannels;
    return 0;
}

int sizeValue(const json& value, const std::string& key)
{
    const double d = value.is_number() ? value.get<double>() : 0.0;
    if (!value.is_number() || !std::isfinite(d) || std::floor(d) != d || d < 1.0)
        damaged("invalid \"" + printable(key) + "\"");
    if (d > sizeLimitFor(key))
        tooLarge(printable(key) + " " + number(d) + ", the limit is " + std::to_string(sizeLimitFor(key)));
    return (int) d;
}

// Every number in the settings must be finite and modest (NAM converts them to int and float unchecked, which is
// undefined behaviour out of range); sizes must be positive integers within their caps. Nested models are checked
// on their own by checkModel.
void checkSettings(const json& node, const std::string& key)
{
    if (node.is_object())
    {
        for (const auto& [childKey, child] : node.items())
            if (childKey != "weights" && childKey != "metadata" && childKey != "condition_dsp" && childKey != "model"
                && childKey != "models")
                checkSettings(child, childKey);
    }
    else if (node.is_array())
    {
        for (const auto& element : node)
            checkSettings(element, key);
    }
    else if (sizeLimitFor(key) > 0 && (node.is_string() || node.is_boolean()))
    {
        damaged("invalid \"" + printable(key) + "\"");
    }
    else if (node.is_number())
    {
        const double d = node.get<double>();
        if (!std::isfinite(d) || std::abs(d) > 1.0e7)
            damaged("the setting \"" + printable(key) + "\" is out of range");
        if (sizeLimitFor(key) > 0)
            sizeValue(node, key);
    }
}

int requiredSize(const json& config, const char* key)
{
    if (!config.contains(key))
        damaged(std::string("missing \"") + key + "\"");
    return sizeValue(config[key], key);
}

int optionalSize(const json& config, const char* key, int fallback)
{
    return config.contains(key) ? sizeValue(config[key], key) : fallback;
}

// Weight counts of NAM's building blocks (Conv1x1, Conv1D; see NAM/dsp.cpp and conv1d.cpp). A depthwise convolution
// (groups == in == out) stores in * kernel weights, which is what the grouped formula gives too.
juce::int64 conv1dWeights(juce::int64 in, juce::int64 out, juce::int64 kernel, bool bias, juce::int64 groups)
{
    if (in < 1 || out < 1 || kernel < 1 || groups < 1)
        damaged("invalid layer sizes");
    if (in % groups != 0 || out % groups != 0)
        damaged("channel groups don't divide the channels");
    return out * (in / groups) * kernel + (bias ? out : 0);
}

juce::int64 conv1x1Weights(juce::int64 in, juce::int64 out, bool bias, juce::int64 groups)
{
    return conv1dWeights(in, out, 1, bias, groups);
}

juce::int64 lstmWeights(const json& config)
{
    const juce::int64 layers = requiredSize(config, "num_layers");
    const juce::int64 input = requiredSize(config, "input_size");
    const juce::int64 hidden = requiredSize(config, "hidden_size");
    if (optionalSize(config, "in_channels", 1) != input)
        damaged("its input sizes don't match"); // LSTM copies in_channels samples into an input_size vector
    const juce::int64 out = optionalSize(config, "out_channels", 1);
    juce::int64 count = 0;
    for (juce::int64 layer = 0; layer < layers; ++layer)
    {
        const juce::int64 in = layer == 0 ? input : hidden;
        count += 4 * hidden * (in + hidden) + 4 * hidden + 2 * hidden; // gates, biases, initial hidden and cell state
    }
    return count + out * hidden + out;
}

// A per-channel PReLU holds one slope per channel it is applied to. NAM doesn't check this in Release: an empty list
// divides by zero (pos % 0) and a short one reads past its end.
void checkSlopes(const nam::activations::ActivationConfig& activation, juce::int64 channels)
{
    if (activation.negative_slopes.has_value() && (juce::int64) activation.negative_slopes->size() != channels)
        damaged("its activation slopes don't match its channels");
}

void checkModel(const json& model, int nesting, size_t& totalWeights);

// Counts through NAM's own parser, so defaults and legacy spellings match what NAM builds; see LayerArray, Layer and
// Head in NAM/wavenet. Also caps the receptive field.
juce::int64 waveNetWeights(const json& config, double modelRate, int nesting, size_t& totalWeights)
{
    if (!config.contains("layers") || !config["layers"].is_array() || config["layers"].empty())
        damaged("a WaveNet with no layers");
    if (config["layers"].size() > (size_t) Limits::maxLayers)
        tooLarge(std::to_string(config["layers"].size()) + " layer arrays");
    for (const auto& layerArray : config["layers"])
    {
        if (!layerArray.is_object() || !layerArray.contains("dilations") || !layerArray["dilations"].is_array()
            || layerArray["dilations"].empty())
            damaged("a layer array without \"dilations\"");
        if (layerArray["dilations"].size() > (size_t) Limits::maxLayers)
            tooLarge(std::to_string(layerArray["dilations"].size()) + " layers in one array");
    }
    // parse_config_json builds the condition DSP through nam::get_dsp, so it's checked first.
    if (config.contains("condition_dsp") && !config["condition_dsp"].is_null())
        checkModel(config["condition_dsp"], nesting + 1, totalWeights);

    const auto parsed = nam::wavenet::parse_config_json(config, modelRate);
    using nam::wavenet::GatingMode;
    juce::int64 count = 0;
    // NAM checks some of how the arrays fit together; the rest would be out-of-bounds products and copies at process
    // time: array 0 reads the input, each later array the previous one's layer and head outputs, all the condition.
    const juce::int64 conditionDim =
        parsed.condition_dsp != nullptr ? parsed.condition_dsp->NumOutputChannels() : parsed.in_channels;
    const nam::wavenet::LayerArrayParams* previous = nullptr;
    juce::int64 receptiveField = 0;
    for (const auto& p : parsed.layer_array_params)
    {
        const juce::int64 headOutputSize = p.head1x1_params.active ? p.head1x1_params.out_channels : p.bottleneck;
        const juce::int64 expectedInput = previous != nullptr ? previous->channels : parsed.in_channels;
        if (p.condition_size != conditionDim || p.input_size != expectedInput
            || (previous != nullptr && headOutputSize != previous->head_size))
            damaged("its layer sizes don't fit together");
        previous = &p;
        const juce::int64 channels = p.channels, bottleneck = p.bottleneck, condition = p.condition_size;
        const juce::int64 head1x1Out = p.head1x1_params.out_channels;
        count += conv1x1Weights(p.input_size, channels, false, 1); // rechannel
        for (size_t i = 0; i < p.dilations.size(); ++i)
        {
            const juce::int64 z = p.gating_modes[i] != GatingMode::NONE ? 2 * bottleneck : bottleneck;
            // Without gating the activation runs on z (bottleneck rows); with it, each half of z is bottleneck rows.
            checkSlopes(p.activation_configs[i], bottleneck);
            if (p.gating_modes[i] != GatingMode::NONE)
                checkSlopes(p.secondary_activation_configs[i], bottleneck);
            count += conv1dWeights(channels, z, p.kernel_sizes[i], true, p.groups_input);
            count += conv1x1Weights(condition, z, false, p.groups_input_mixin);
            if (p.layer1x1_params.active)
                count += conv1x1Weights(bottleneck, channels, true, p.layer1x1_params.groups);
            if (p.head1x1_params.active)
                count += conv1x1Weights(bottleneck, head1x1Out, true, p.head1x1_params.groups);
            const auto film = [&](const nam::wavenet::_FiLMParams& f, juce::int64 dim, bool enabled)
            {
                if (f.active && enabled)
                    count += conv1x1Weights(condition, (f.shift ? 2 : 1) * dim, true, f.groups);
            };
            film(p.conv_pre_film_params, channels, true);
            film(p.conv_post_film_params, z, true);
            film(p.input_mixin_pre_film_params, condition, true);
            film(p.input_mixin_post_film_params, z, true);
            film(p.activation_pre_film_params, z, true);
            film(p.activation_post_film_params, bottleneck, true);
            film(p._layer1x1_post_film_params, channels, p.layer1x1_params.active);
            film(p.head1x1_post_film_params, head1x1Out, p.head1x1_params.active);
            receptiveField += (juce::int64) (p.kernel_sizes[i] - 1) * p.dilations[i];
        }
        const juce::int64 headIn = p.head1x1_params.active ? head1x1Out : bottleneck;
        count += conv1dWeights(headIn, p.head_size, p.head_kernel_size, p.head_bias, 1); // head rechannel
        receptiveField += (juce::int64) (p.head_kernel_size - 1) * p.head_dilation;
    }
    if (parsed.with_head && parsed.head_params.has_value())
    {
        const auto& head = *parsed.head_params;
        juce::int64 in = head.in_channels;
        for (size_t i = 0; i < head.kernel_sizes.size(); ++i)
        {
            const juce::int64 out = i + 1 == head.kernel_sizes.size() ? head.out_channels : head.channels;
            checkSlopes(head.activation_config, in); // applied to each head convolution's input
            count += conv1dWeights(in, out, head.kernel_sizes[i], true, 1);
            receptiveField += head.kernel_sizes[i] - 1;
            in = out;
        }
    }
    if (receptiveField > Limits::maxReceptiveField)
        tooLarge("receptive field of " + std::to_string(receptiveField) + " samples");
    return count + 1; // head_scale
}

double modelSampleRate(const json& model)
{
    if (!model.contains("sample_rate"))
        return -1.0;
    const auto& value = model["sample_rate"];
    if (!value.is_number() || !std::isfinite(value.get<double>()))
        damaged("invalid sample rate");
    const double rate = value.get<double>();
    if (rate != -1.0 && (rate < Limits::minSampleRate || rate > Limits::maxSampleRate))
        throw LoadError("This capture's sample rate (" + number(rate) + " Hz) isn't supported");
    return rate;
}

// One NAM model object (the file itself, or a nested one): structure, settings, weights and their count.
void checkModel(const json& model, int nesting, size_t& totalWeights)
{
    if (nesting > Limits::maxModelNesting)
        tooLarge("models nested too deeply");
    if (!model.is_object())
        damaged("it isn't a capture");
    for (const char* key : { "version", "architecture", "config", "weights" })
        if (!model.contains(key))
            damaged(std::string("missing \"") + key + "\"");

    const auto& version = model["version"];
    if (!version.is_string())
        damaged("invalid \"version\"");
    bool supported = false;
    try
    {
        supported = nam::is_version_supported(version.get<std::string>()) != nam::Supported::NO;
    }
    catch (const std::exception&)
    {
    }
    if (!supported)
        throw LoadError("This capture's file format (version " + printable(version.get<std::string>())
                        + ") isn't supported");

    const auto& architectureValue = model["architecture"];
    if (!architectureValue.is_string())
        damaged("invalid \"architecture\"");
    const auto architecture = architectureValue.get<std::string>();
    // Not ConvNet: NAM's ConvNet::process allocates Eigen matrices on every call, which the audio thread can't do.
    const std::array<const char*, 5> known { "WaveNet", "LSTM", "Linear", "SlimmableContainer", "Sequential" };
    if (std::none_of(known.begin(), known.end(), [&](const char* name) { return architecture == name; }))
        throw LoadError("This capture uses an unsupported architecture (\"" + printable(architecture) + "\")");

    const double rate = modelSampleRate(model);

    if (model.contains("metadata") && !model["metadata"].is_null())
    {
        const auto& metadata = model["metadata"];
        if (!metadata.is_object())
            damaged("invalid \"metadata\"");
        // NAM reads these as doubles; the processor turns loudness into a gain.
        for (const char* key : { "loudness", "input_level_dbu", "output_level_dbu" })
            if (metadata.contains(key) && !metadata[key].is_null())
                if (!metadata[key].is_number() || !std::isfinite(metadata[key].get<double>())
                    || std::abs(metadata[key].get<double>()) > 200.0)
                    damaged(std::string("invalid \"") + key + "\"");
    }

    const auto& config = model["config"];
    if (!config.is_object())
        damaged("invalid \"config\"");
    checkSettings(config, "config");

    const auto& weights = model["weights"];
    if (!weights.is_array())
        damaged("invalid \"weights\"");
    totalWeights += weights.size();
    if (totalWeights > Limits::maxWeights)
        tooLarge(std::to_string(totalWeights) + " weights, the limit is " + std::to_string(Limits::maxWeights));
    for (const auto& weight : weights)
    {
        if (!weight.is_number())
            damaged("weights that aren't numbers");
        const double w = weight.get<double>();
        if (!std::isfinite(w))
            damaged("weights contain NaN or infinity");
        if (std::abs(w) > (double) FLT_MAX)
            damaged("weights are out of range");
    }

    const auto children = [&](const char* key, bool entriesWrapModel)
    {
        if (!config.contains(key) || !config[key].is_array() || config[key].empty())
            damaged(std::string("missing \"") + key + "\"");
        if (config[key].size() > (size_t) Limits::maxSubmodels)
            tooLarge(std::to_string(config[key].size()) + " models in one file");
        for (const auto& entry : config[key])
        {
            if (!entriesWrapModel)
            {
                checkModel(entry, nesting + 1, totalWeights);
                continue;
            }
            if (!entry.is_object() || !entry.contains("max_value") || !entry["max_value"].is_number()
                || !entry.contains("model"))
                damaged("invalid container entry");
            checkModel(entry["model"], nesting + 1, totalWeights);
        }
    };

    juce::int64 expected = -1;
    if (architecture == "SlimmableContainer")
        children("submodels", true); // NAM ignores top-level weights here
    else if (architecture == "Sequential")
        children("models", false); // and rejects them here
    else if (architecture == "LSTM")
        expected = lstmWeights(config);
    else if (architecture == "WaveNet")
        expected = waveNetWeights(config, rate, nesting, totalWeights);
    // Linear checks its own weight count before reading.

    if (expected >= 0 && (juce::int64) weights.size() < expected)
        damaged("truncated weights");
    if (expected >= 0 && (juce::int64) weights.size() > expected)
        damaged("unexpected extra weights");
}

// "Could not load WAV impulse response [path]: reason" -> "reason", so no path reaches the player.
std::string wavReason(const std::string& what)
{
    const auto at = what.rfind("]: ");
    return printable(at == std::string::npos ? what : what.substr(at + 3));
}

struct Built
{
    std::unique_ptr<nam::DSP> dsp;
    std::string architecture;
};

Built buildImpulseResponse(const juce::File& file, const nam::DspLoadOptions& options)
{
    const std::filesystem::path path(file.getFullPathName().toWideCharPointer());
    nam::dspData data;
    Built built { nullptr, "IR" };
    try
    {
        built.dsp = nam::get_dsp(path, data, options);
    }
    catch (const std::exception& e)
    {
        const auto reason = wavReason(e.what());
        if (reason.find("non-finite") != std::string::npos)
            throw LoadError("This impulse response's file is damaged (samples are NaN or infinity)");
        throw LoadError("This impulse response can't be read (" + reason + ")");
    }

    const double rate = data.expected_sample_rate;
    if (!(rate >= Limits::minSampleRate && rate <= Limits::maxSampleRate))
        throw LoadError("This impulse response's sample rate (" + number(rate) + " Hz) isn't supported");
    const size_t channels = (size_t) std::max(1, built.dsp->NumOutputChannels());
    const size_t length = data.weights.size() / channels;
    if (length > (size_t) Limits::maxIrSamples || (double) length > Limits::maxIrSeconds * rate)
        throw LoadError("This impulse response is too long (" + juce::String((double) length / rate, 1).toStdString()
                        + " s, the limit is " + juce::String(Limits::maxIrSeconds, 0).toStdString() + " s)");
    if (std::any_of(data.weights.begin(), data.weights.end(), [](float w) { return !std::isfinite(w); }))
        throw LoadError("This impulse response's file is damaged (samples are NaN or infinity)");
    return built;
}

Built buildCapture(const juce::File& file, const nam::DspLoadOptions& options)
{
    juce::MemoryBlock data;
    if (!file.loadFileAsData(data))
        throw LoadError("The file can't be read");
    const std::string text(static_cast<const char*>(data.getData()), data.getSize());
    checkDepth(text);

    json model;
    try
    {
        model = json::parse(text);
    }
    catch (const json::parse_error& e)
    {
        // The parser reports a position past the last byte when the text ends early.
        damaged(e.byte > text.size() ? "the file is cut short" : "it isn't valid JSON");
    }
    catch (const json::out_of_range&)
    {
        damaged("a number in it is out of range"); // e.g. 1e999, which nlohmann refuses to parse
    }

    size_t totalWeights = 0;
    checkModel(model, 0, totalWeights);
    return { nam::get_dsp(model, options), model["architecture"].get<std::string>() };
}

Built build(const juce::File& file)
{
    if (!file.existsAsFile())
        throw LoadError("The file can't be found");
    const auto bytes = file.getSize();
    if (bytes == 0)
        throw LoadError("The file is empty");
    if (bytes > Limits::maxFileBytes)
        throw LoadError("The file is too large (" + juce::String((double) bytes / (1024.0 * 1024.0), 1).toStdString()
                        + " MB, the limit is " + std::to_string(Limits::maxFileBytes / (1024 * 1024)) + " MB)");

    // Defer prewarm to prepare(), once we know the processing rate and block size.
    nam::DspLoadOptions options;
    options.prewarm = false;
    return file.hasFileExtension("wav") ? buildImpulseResponse(file, options) : buildCapture(file, options);
}
} // namespace

std::unique_ptr<NamModel> NamModel::load(const juce::File& file)
{
    try
    {
        auto built = build(file);
        if (built.dsp == nullptr || built.dsp->NumInputChannels() != 1 || built.dsp->NumOutputChannels() < 1
            || built.dsp->NumOutputChannels() > 2)
            throw LoadError("This capture has an unsupported channel layout (expected mono in, mono or stereo out)");
        validateRender(*built.dsp, built.architecture == "IR");
        return std::unique_ptr<NamModel>(new NamModel(std::move(built.dsp), file, built.architecture));
    }
    catch (const LoadError&)
    {
        throw;
    }
    catch (const umbriel::JsonAssertion&)
    {
        damaged("a required setting is missing");
    }
    catch (const json::type_error&)
    {
        damaged("a setting has the wrong type");
    }
    catch (const json::out_of_range&)
    {
        damaged("a required setting is missing");
    }
    catch (const json::exception&)
    {
        damaged("its settings can't be read");
    }
    catch (const std::bad_alloc&)
    {
        tooLarge("not enough memory to load it");
    }
    catch (const std::length_error&)
    {
        tooLarge("its buffers would be too large");
    }
    catch (const std::exception& e)
    {
        const std::string what = e.what();
        if (what.find("activation") != std::string::npos)
            throw LoadError("This capture uses an unsupported activation function");
        if (what.find("eight") != std::string::npos) // "Weight mismatch", "weight stream exhausted"
            damaged("its weights don't match its settings");
        damaged("its settings are inconsistent");
    }
    catch (...)
    {
        damaged("unknown problem");
    }
}

void NamModel::validateRender(nam::DSP& dsp, bool isImpulseResponse)
{
    const std::string subject = isImpulseResponse ? "This impulse response" : "This capture";
    const auto fail = [&](const std::string& why) { throw LoadError(subject + " failed its test render (" + why + ")"); };

    const double expected = dsp.GetExpectedSampleRate();
    const double rate = expected > 0.0 ? expected : 48000.0;
    constexpr int blockSize = 256;
    const int numSamples = (int) std::lround(0.25 * rate);

    // A bass note: low E (41.2 Hz) with its third harmonic region, faded in over 10 ms. Peak 0.4.
    std::vector<float> input((size_t) numSamples);
    for (int n = 0; n < numSamples; ++n)
    {
        const double t = n / rate;
        const double fade = std::min(1.0, t / 0.01);
        input[(size_t) n] = (float) (fade * (0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 41.2 * t)
                                             + 0.1 * std::sin(2.0 * juce::MathConstants<double>::pi * 329.6 * t)));
    }
    double inputPeak = 0.0;
    for (const float x : input)
        inputPeak = std::max(inputPeak, (double) std::abs(x));

    const int outputs = dsp.NumOutputChannels();
    std::vector<std::vector<float>> outputBuffers((size_t) outputs, std::vector<float>((size_t) blockSize));
    std::vector<float*> outputPointers;
    for (auto& buffer : outputBuffers)
        outputPointers.push_back(buffer.data());

    const auto renderOnce = [&](const std::string& size)
    {
        double outputPeak = 0.0;
        try
        {
            dsp.Reset(rate, blockSize);
            for (int start = 0; start < numSamples; start += blockSize)
            {
                const int n = std::min(blockSize, numSamples - start);
                float* in[] = { input.data() + start };
                dsp.process(in, outputPointers.data(), n);
                for (const auto& buffer : outputBuffers)
                    for (int i = 0; i < n; ++i)
                    {
                        if (!std::isfinite(buffer[(size_t) i]))
                            fail("its output" + size + " contains NaN or infinity");
                        outputPeak = std::max(outputPeak, (double) std::abs(buffer[(size_t) i]));
                    }
            }
        }
        catch (const LoadError&)
        {
            throw;
        }
        catch (const std::exception&)
        {
            fail("it can't process audio" + size);
        }

        const double gainDb = outputPeak > 0.0 ? 20.0 * std::log10(outputPeak / inputPeak) : -1000.0;
        if (gainDb < Limits::minRenderGainDb)
            fail("its output" + size + " is silent");
        if (gainDb > Limits::maxRenderGainDb)
            fail("its output" + size + " is " + std::to_string((int) gainDb) + " dB louder than its input");
    };

    // An A2 model holds two networks; the processor can switch to either, so both must pass. It starts at Full.
    if (auto* container = dynamic_cast<nam::container::ContainerModel*>(&dsp))
    {
        container->SetSlimmableSize(0.0);
        renderOnce(" at Lite size");
        container->SetSlimmableSize(1.0);
    }
    renderOnce("");
}

std::unique_ptr<NamModel> NamModel::fromDsp(std::unique_ptr<nam::DSP> dsp, const juce::String& description)
{
    if (dsp == nullptr || dsp->NumInputChannels() != 1 || dsp->NumOutputChannels() < 1 || dsp->NumOutputChannels() > 2)
        throw std::runtime_error("Unsupported channel layout (expected mono in, mono or stereo out)");
    return std::unique_ptr<NamModel>(new NamModel(std::move(dsp), {}, description.toStdString()));
}

NamModel::NamModel(std::unique_ptr<nam::DSP> dspToUse, const juce::File& sourceFile, std::string architectureName)
    : dsp(std::move(dspToUse)), file(sourceFile), architecture(std::move(architectureName))
{
}

void NamModel::prepare(double hostSampleRate, int maxBlockSize)
{
    const double modelRate = dsp->GetExpectedSampleRate();
    const bool needsResampling = !dsp->SupportsArbitrarySampleRate() && modelRate > 0.0
                                 && std::abs(modelRate - hostSampleRate) > 0.5;

    // Until everything below succeeds, process() must not use a half-prepared resampler.
    resampling = false;
    int nativeBlockSize = maxBlockSize;
    if (needsResampling)
    {
        resampler.prepare(hostSampleRate, modelRate, maxBlockSize);
        nativeBlockSize = resampler.getMaxModelBlockSize();
        dsp->Reset(modelRate, nativeBlockSize);
    }
    else
    {
        dsp->Reset(hostSampleRate, maxBlockSize);
    }

    extraOutput.assign((size_t) nativeBlockSize, 0.0f);
    resampling = needsResampling;
}

void NamModel::processNative(float* input, float* output, int numFrames)
{
    float* in[] = { input };
    outputPointers[0] = output;
    outputPointers[1] = extraOutput.data();
    dsp->process(in, outputPointers.data(), numFrames);
}

void NamModel::process(const float* input, float* output, int numFrames)
{
    if (resampling)
        resampler.process(input, output, numFrames, [this](float* in, float* out, int n) { processNative(in, out, n); });
    else
        processNative(const_cast<float*>(input), output, numFrames);
}

nam::SlimmableModel* NamModel::getSlimmable()
{
    return dynamic_cast<nam::container::ContainerModel*>(dsp.get());
}

const nam::SlimmableModel* NamModel::getSlimmable() const
{
    return dynamic_cast<const nam::container::ContainerModel*>(dsp.get());
}

juce::String NamModel::describe() const
{
    // What a player reads on the capture's card, the most telling parts first (the chain row shows the first two):
    // "A2 · 48 kHz · Full/Lite · loudness -26.4 dB". An A2 file's architecture is NAM's "SlimmableContainer".
    juce::StringArray parts;
    parts.add(architecture.empty() ? juce::String("Unknown type")
              : architecture == "SlimmableContainer" ? juce::String("A2") : juce::String(architecture));

    const double kHz = dsp->GetExpectedSampleRate() / 1000.0;
    parts.add(kHz > 0.0 ? juce::String(kHz, kHz == std::round(kHz) ? 0 : 1) + " kHz" : juce::String("rate unknown"));

    if (resampling)
        parts.add("resampling");
    if (getSlimmable() != nullptr)
        parts.add("Full/Lite");
    if (dsp->HasLoudness())
        parts.add("loudness " + juce::String(dsp->GetLoudness(), 1) + " dB");

    return parts.joinIntoString(descriptionSeparator());
}
