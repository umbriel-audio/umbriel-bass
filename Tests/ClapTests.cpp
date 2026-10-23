// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Hosts the shipped Umbriel Bass.clap with a minimal CLAP host built on the clap headers (JUCE can't host CLAPs).
// Like the "Shipped VST3" test, this is what exercises how the CLAP binary is linked: if NAM's objects reach it
// through a static library, its architecture registrations are dropped and the restored model can't load.

#include <cmath>
#include <cstring>
#include <vector>

#include <clap/clap.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"

namespace
{
constexpr double sampleRate = 48000.0;
constexpr uint32_t blockSize = 512;
constexpr const char* clapId = "com.umbrielaudio.umbriel-bass";

juce::File a2Model() { return juce::File(UMBRIEL_EXAMPLE_MODELS).getChildFile("A2.nam"); }

// Low E plus its octave, re-plucked every half second (same stand-in for a bass DI as the other audio tests).
std::vector<float> bassSignal(double rate, double seconds)
{
    std::vector<float> signal((size_t) (rate * seconds));
    const double twoPi = juce::MathConstants<double>::twoPi;
    for (size_t i = 0; i < signal.size(); ++i)
    {
        const double t = (double) i / rate;
        const double envelope = std::exp(-std::fmod(t, 0.5) * 6.0);
        signal[i] = (float) (envelope * (0.3 * std::sin(twoPi * 41.2 * t) + 0.15 * std::sin(twoPi * 82.4 * t)));
    }
    return signal;
}

double rms(const std::vector<float>& samples, size_t from = 0)
{
    double sum = 0.0;
    for (size_t i = from; i < samples.size(); ++i)
        sum += (double) samples[i] * samples[i];
    return std::sqrt(sum / (double) juce::jmax<size_t>(1, samples.size() - from));
}

// The host side of the CLAP ABI. Its only extension is clap.params, to record rescan requests; main-thread
// callbacks are run by the test itself.
struct TestHost
{
    clap_host_t host {};
    clap_host_params_t params {};
    bool callbackRequested = false;
    clap_param_rescan_flags rescanFlags = 0;

    TestHost()
    {
        params.rescan = [](const clap_host_t* h, clap_param_rescan_flags flags)
        { static_cast<TestHost*>(h->host_data)->rescanFlags |= flags; };
        params.clear = [](const clap_host_t*, clap_id, clap_param_clear_flags) {};
        params.request_flush = [](const clap_host_t*) {};

        host.clap_version = CLAP_VERSION;
        host.host_data = this;
        host.name = "UmbrielBassTests";
        host.vendor = "Umbriel Audio";
        host.url = "";
        host.version = "0";
        host.get_extension = [](const clap_host_t* h, const char* id) -> const void*
        { return std::strcmp(id, CLAP_EXT_PARAMS) == 0 ? &static_cast<const TestHost*>(h->host_data)->params : nullptr; };
        host.request_restart = [](const clap_host_t*) {};
        host.request_process = [](const clap_host_t*) {};
        host.request_callback = [](const clap_host_t* h) { static_cast<TestHost*>(h->host_data)->callbackRequested = true; };
    }
};

struct ReadStream
{
    clap_istream_t stream {};
    const juce::MemoryBlock& data;
    size_t position = 0;

    explicit ReadStream(const juce::MemoryBlock& source) : data(source)
    {
        stream.ctx = this;
        stream.read = [](const clap_istream_t* s, void* buffer, uint64_t size) -> int64_t
        {
            auto& self = *static_cast<ReadStream*>(s->ctx);
            const auto n = (size_t) juce::jmin<uint64_t>(size, self.data.getSize() - self.position);
            std::memcpy(buffer, static_cast<const char*>(self.data.getData()) + self.position, n);
            self.position += n;
            return (int64_t) n;
        };
    }
};

struct WriteStream
{
    clap_ostream_t stream {};
    juce::MemoryBlock data;

    WriteStream()
    {
        stream.ctx = this;
        stream.write = [](const clap_ostream_t* s, const void* buffer, uint64_t size) -> int64_t
        {
            static_cast<WriteStream*>(s->ctx)->data.append(buffer, (size_t) size);
            return (int64_t) size;
        };
    }
};

clap_input_events_t emptyInputEvents()
{
    clap_input_events_t events {};
    events.size = [](const clap_input_events_t*) -> uint32_t { return 0; };
    events.get = [](const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; };
    return events;
}

clap_output_events_t discardingOutputEvents()
{
    clap_output_events_t events {};
    events.try_push = [](const clap_output_events_t*, const clap_event_header_t*) { return true; };
    return events;
}

clap_audio_port_info_t mainPort(const clap_plugin_t& plugin, const clap_plugin_audio_ports_t& ports, bool isInput)
{
    clap_audio_port_info_t info {};
    if (ports.count(&plugin, isInput) == 0 || !ports.get(&plugin, 0, isInput, &info))
        return {};
    return info;
}
} // namespace

class ClapTests : public juce::UnitTest
{
public:
    ClapTests() : juce::UnitTest("Umbriel Bass: Shipped CLAP", "Shipped") {}

    void runTest() override
    {
        beginTest("Shipped CLAP restores a session with an A2 model and matches in-process output");

        juce::DynamicLibrary library;
        expect(library.open(UMBRIEL_CLAP_PATH), "Couldn't load the CLAP at " + juce::String(UMBRIEL_CLAP_PATH));
        const auto* entry = static_cast<const clap_plugin_entry_t*>(library.getFunction("clap_entry"));
        expect(entry != nullptr, "The CLAP exports no clap_entry");
        if (entry == nullptr)
            return;
        expect(clap_version_is_compatible(entry->clap_version), "Incompatible CLAP version");
        const bool initialised = entry->init(UMBRIEL_CLAP_PATH);
        expect(initialised, "clap_entry.init failed");
        if (!initialised)
            return; // deinit is only valid after a successful init

        hostPlugin(*entry);

        entry->deinit();
    }

private:
    void hostPlugin(const clap_plugin_entry_t& entry)
    {
        const auto* factory = static_cast<const clap_plugin_factory_t*>(entry.get_factory(CLAP_PLUGIN_FACTORY_ID));
        expect(factory != nullptr, "The CLAP has no plugin factory");
        if (factory == nullptr)
            return;
        expectEquals((int) factory->get_plugin_count(factory), 1);
        const auto* descriptor = factory->get_plugin_descriptor(factory, 0);
        expect(descriptor != nullptr && juce::String(descriptor->id) == clapId,
               "Unexpected CLAP ID: " + juce::String(descriptor != nullptr ? descriptor->id : "(none)"));

        TestHost host;
        const auto* plugin = factory->create_plugin(factory, &host.host, clapId);
        expect(plugin != nullptr, "Couldn't create the CLAP plugin");
        if (plugin == nullptr)
            return;
        const bool initialised = plugin->init(plugin);
        expect(initialised, "Couldn't init the CLAP plugin");
        if (!initialised)
        {
            plugin->destroy(plugin); // destroy is the only call allowed after a failed init
            return;
        }

        const auto* state = static_cast<const clap_plugin_state_t*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
        const auto* ports = static_cast<const clap_plugin_audio_ports_t*>(plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
        expect(state != nullptr && ports != nullptr, "The CLAP lacks the state or audio-ports extension");

        if (state != nullptr && ports != nullptr)
        {
            // Session restore: CLAP hosts hand the plugin's saved state straight back to it.
            UmbrielProcessor reference;
            reference.setRateAndBufferSizeDetails(sampleRate, (int) blockSize);
            reference.prepareToPlay(sampleRate, (int) blockSize);
            expectEquals(reference.loadFile(UmbrielProcessor::Slot::model, a2Model()), juce::String());
            juce::MemoryBlock session;
            reference.getStateInformation(session);

            ReadStream in(session);
            host.rescanFlags = 0;
            expect(state->load(plugin, &in.stream), "clap.state load failed");
            // CLAP hosts only re-read parameter values when asked (clap-juce-extensions needed a patch for this).
            expect((host.rescanFlags & CLAP_PARAM_RESCAN_VALUES) != 0, "state load didn't request a parameter values rescan");

            // The plugin only writes a model path back if the model actually loaded.
            WriteStream out;
            expect(state->save(plugin, &out.stream), "clap.state save failed");
            juce::String savedModelPath;
            if (const auto saved = juce::AudioProcessor::getXmlFromBinary(out.data.getData(), (int) out.data.getSize()))
                savedModelPath = saved->getStringAttribute("modelPath");
            expect(savedModelPath.endsWith("A2.nam"), "hosted CLAP didn't load the model; saved path: '" + savedModelPath + "'");

            const auto inPort = mainPort(*plugin, *ports, true);
            const auto outPort = mainPort(*plugin, *ports, false);
            const auto inputs = inPort.channel_count;
            const auto outputs = outPort.channel_count;
            expect(inputs >= 1 && outputs >= 1, "Expected main audio ports, got " + juce::String(inputs) + " in, "
                                                     + juce::String(outputs) + " out");
            // CLAP in-place pairs must have matching layouts; mono in / stereo out can't be one.
            expect(inPort.in_place_pair == CLAP_INVALID_ID || inputs == outputs,
                   "main ports are an in-place pair with " + juce::String(inputs) + " in, " + juce::String(outputs) + " out");

            if (inputs >= 1 && outputs >= 1 && plugin->activate(plugin, sampleRate, 1, blockSize))
            {
                const auto signal = bassSignal(sampleRate, 1.0);
                const auto hosted = render(*plugin, host, signal, inputs, outputs);
                plugin->deactivate(plugin);

                std::vector<float> inProcess(signal.size());
                juce::AudioBuffer<float> buffer(2, (int) blockSize);
                juce::MidiBuffer midi;
                for (size_t position = 0; position < signal.size(); position += blockSize)
                {
                    const int n = (int) juce::jmin<size_t>(blockSize, signal.size() - position);
                    buffer.setSize(2, n, false, false, true);
                    buffer.clear();
                    buffer.copyFrom(0, 0, signal.data() + position, n);
                    reference.processBlock(buffer, midi);
                    std::copy_n(buffer.getReadPointer(0), n, inProcess.begin() + (std::ptrdiff_t) position);
                }

                // Skip the first 100 ms: the reference loaded its model after prepareToPlay, so its normalisation
                // gain ramps in, while the hosted plugin restored state before activating.
                constexpr size_t settled = 4800;
                std::vector<float> difference;
                for (size_t i = settled; i < hosted.size(); ++i)
                    difference.push_back(hosted[i] - inProcess[i]);
                expectGreaterThan(rms(hosted, settled), 1.0e-3);
                expectLessThan(rms(difference), rms(inProcess, settled) * 1.0e-4);
            }
            else
            {
                expect(false, "Couldn't activate the CLAP plugin");
            }
        }

        if (host.callbackRequested)
            plugin->on_main_thread(plugin);
        plugin->destroy(plugin);
    }

    // Plays the signal into every input channel and returns output channel 0 (the outputs are identical copies).
    std::vector<float> render(const clap_plugin_t& plugin, TestHost& host, const std::vector<float>& signal,
                              uint32_t inputs, uint32_t outputs)
    {
        std::vector<std::vector<float>> in(inputs, std::vector<float>(blockSize));
        std::vector<std::vector<float>> out(outputs, std::vector<float>(blockSize));
        std::vector<float*> inPointers, outPointers;
        for (auto& channel : in)
            inPointers.push_back(channel.data());
        for (auto& channel : out)
            outPointers.push_back(channel.data());

        clap_audio_buffer_t inBuffer {};
        inBuffer.data32 = inPointers.data();
        inBuffer.channel_count = inputs;
        clap_audio_buffer_t outBuffer {};
        outBuffer.data32 = outPointers.data();
        outBuffer.channel_count = outputs;
        const auto inEvents = emptyInputEvents();
        const auto outEvents = discardingOutputEvents();

        clap_process_t process {};
        process.steady_time = 0;
        process.audio_inputs = &inBuffer;
        process.audio_outputs = &outBuffer;
        process.audio_inputs_count = 1;
        process.audio_outputs_count = 1;
        process.in_events = &inEvents;
        process.out_events = &outEvents;

        std::vector<float> result(signal.size());
        expect(plugin.start_processing(&plugin), "start_processing failed");
        for (size_t position = 0; position < signal.size(); position += blockSize)
        {
            const auto n = (uint32_t) juce::jmin<size_t>(blockSize, signal.size() - position);
            for (auto& channel : in)
                std::copy_n(signal.data() + position, n, channel.begin());
            process.frames_count = n;
            expect(plugin.process(&plugin, &process) != CLAP_PROCESS_ERROR, "process returned CLAP_PROCESS_ERROR");
            process.steady_time += n;

            std::copy_n(out[0].begin(), n, result.begin() + (std::ptrdiff_t) position);
            for (uint32_t c = 1; c < outputs; ++c)
                expect(std::equal(out[c].begin(), out[c].begin() + n, out[0].begin()), "output channels differ");
        }
        plugin.stop_processing(&plugin);

        if (host.callbackRequested)
        {
            host.callbackRequested = false;
            plugin.on_main_thread(&plugin);
        }
        return result;
    }
};

static ClapTests clapTests;
