// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Versioned fixtures (N31), category "VersionFixtures". Every release adds Tests/fixtures/versions/<version>/ with a
// session blob and a rig file saved by that version, plus expected.json (the values they were saved with and the level
// of a short render). Every folder must keep loading in every later build: parameters restore to the recorded values,
// the rig parses and applies, and a render is finite and within a tolerance of the recorded level. Values are compared
// after parsing, never byte for byte. The current CMake project version must have a folder (see RELEASING.md).
//
// Generating a new version's folder (test-only mode; never overwrites an existing folder):
//   $env:UMBRIEL_WRITE_VERSION_FIXTURES = "<checkout>\Tests\fixtures\versions"; UmbrielBassTests VersionFixtures

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "state/ParamIds.h"
#include "state/Rig.h"

namespace
{
namespace ids = umbriel::params;
namespace state = umbriel::state;

constexpr double fs = 48000.0;
constexpr int blockSize = 512;
constexpr double pi = 3.14159265358979323846;
constexpr double renderSeconds = 3.0;
constexpr double measureFromSeconds = 0.5; // past the parameter smoothing after a restore
constexpr double levelToleranceDb = 0.5;

const juce::File versionsDir { UMBRIEL_VERSION_FIXTURES };
const juce::String currentVersion { UMBRIEL_PROJECT_VERSION };

const juce::File& scratchDirectory()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-version-fixtures-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

std::unique_ptr<UmbrielProcessor> makeProcessor()
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->getModelStore().setRoot(scratchDirectory().getChildFile("store-" + juce::Uuid().toDashedString()));
    processor->setRateAndBufferSizeDetails(fs, blockSize);
    processor->prepareToPlay(fs, blockSize);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const char* id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    jassert(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

float parameterValue(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

float tolerance(const ids::Spec& spec) { return 1.0e-4f * (spec.maxValue - spec.minValue) + 1.0e-5f; }

// Plucked bass notes (E1, A1, D2, G2; fundamental plus a second harmonic, decaying), so the gate, Comp and envelope
// filter all move. The same signal for every version: never change it, or old recorded levels stop meaning anything.
double renderRmsDb(UmbrielProcessor& processor, bool& finite)
{
    const std::array<double, 4> notesHz { 41.2, 55.0, 73.42, 98.0 };
    const auto total = (int) (renderSeconds * fs);
    const auto noteLength = (int) (0.5 * fs);
    const auto measureFrom = (int) (measureFromSeconds * fs);
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    double sum = 0.0;
    int counted = 0;
    finite = true;
    for (int start = 0; start < total; start += blockSize)
    {
        buffer.clear();
        for (int i = 0; i < blockSize; ++i)
        {
            const auto n = start + i;
            const auto t = (double) (n % noteLength) / fs;
            const auto f = notesHz[(size_t) (n / noteLength) % notesHz.size()];
            const auto envelope = 0.4 * std::exp(-t / 0.35);
            const auto x = envelope * (std::sin(2.0 * pi * f * t) + 0.3 * std::sin(4.0 * pi * f * t));
            buffer.setSample(0, i, (float) x);
            buffer.setSample(1, i, (float) x);
        }
        processor.processBlock(buffer, midi);
        for (int i = 0; i < blockSize; ++i)
        {
            const auto s = buffer.getSample(0, i);
            finite = finite && std::isfinite(s);
            if (start + i >= measureFrom)
            {
                sum += (double) s * s;
                ++counted;
            }
        }
    }
    return juce::Decibels::gainToDecibels(std::sqrt(sum / juce::jmax(1, counted)), -200.0);
}

// The settings a version's fixtures are saved with: a non-default value in every module that existed at 0.1.0. A
// later version may add values for its own new parameters (its fixtures are new files; old folders never change).
void applyFixtureSettings(UmbrielProcessor& processor)
{
    const std::vector<std::pair<const char*, float>> values {
        { ids::input, 3.0f },          { ids::output, -6.0f },        { ids::normalize, 0.0f },
        { ids::quality, 1.0f },        { ids::subHpf, 2.0f },         { ids::compOn, 1.0f },
        { ids::compAmount, 9.0f },     { ids::compStyle, 1.0f },      { ids::compMix, 80.0f },
        { ids::compRatio, 4.0f },      { ids::compRelease, 150.0f },  { ids::eqBass, 4.0f },
        { ids::eqBassFreq, 0.0f },     { ids::eqLowMid, -2.5f },      { ids::eqLowMidFreq, 500.0f },
        { ids::eqHighMid, 1.5f },      { ids::eqTreble, -3.0f },      { ids::gateOn, 1.0f },
        { ids::gateThreshold, -70.0f }, { ids::gateRelease, 400.0f }, { ids::tunerReference, 442.0f },
        { ids::splitFreq, 120.0f },    { ids::lowGlue, 45.0f },       { ids::drive, 3.0f },
        { ids::grunt, 2.0f },          { ids::attack, -1.0f },        { ids::fizzAuto, 0.0f },
        { ids::fizzFreq, 7000.0f },    { ids::blend, 35.0f },         { ids::alignPolarity, 1.0f },
        { ids::envOn, 1.0f },          { ids::envSound, 1.0f },       { ids::envMix, 40.0f },
        { ids::envSweep, 2.5f },       { ids::translateAmount, 25.0f }, { ids::translateRange, 1200.0f },
    };
    for (const auto& [id, value] : values)
        setParameter(processor, id, value);
}

juce::var paramsObject(UmbrielProcessor& processor, bool rigParametersOnly)
{
    auto* object = new juce::DynamicObject();
    for (size_t i = 0; i < ids::registry.size(); ++i)
        if (!rigParametersOnly || state::isRigParameter(i))
            object->setProperty(ids::registry[i].id, (double) parameterValue(processor, ids::registry[i].id));
    return juce::var(object);
}

juce::var paramsObject(const state::Rig& rig)
{
    auto* object = new juce::DynamicObject();
    for (size_t i = 0; i < ids::registry.size(); ++i)
        if (state::isRigParameter(i))
            object->setProperty(ids::registry[i].id, (double) rig.params[i]);
    return juce::var(object);
}

// Tests/fixtures/versions/<version>/ as this build saves it: session.bin (+ session.xml to read), rig.json and
// expected.json. The expected levels are measured the way the checks measure them: from the files, in a fresh instance.
juce::Result writeFixtures(const juce::File& folder)
{
    if (folder.exists())
        return juce::Result::fail(folder.getFullPathName() + " already exists; fixtures are never overwritten");
    if (!folder.createDirectory())
        return juce::Result::fail("can't create " + folder.getFullPathName());

    auto source = makeProcessor();
    applyFixtureSettings(*source);
    auto rig = source->captureRig("Version fixture " + currentVersion);
    rig.category = "Test";
    rig.description = "Saved by Umbriel Bass " + currentVersion + " for the version fixture tests.";
    source->setCurrentRig("user:version-fixture", rig);

    juce::MemoryBlock blob;
    source->getStateInformation(blob);
    const auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
    if (xml == nullptr)
        return juce::Result::fail("the saved state isn't readable");
    const auto rigJson = rig.toJson();
    if (!folder.getChildFile("session.bin").replaceWithData(blob.getData(), blob.getSize())
        || !folder.getChildFile("rig.json").replaceWithText(rigJson))
        return juce::Result::fail("can't write the fixture files");
    xml->writeTo(folder.getChildFile("session.xml"));

    bool finite = true;
    auto restored = makeProcessor();
    restored->setStateInformation(blob.getData(), (int) blob.getSize());
    const auto sessionLevel = renderRmsDb(*restored, finite);
    state::Rig parsed;
    if (const auto parsedResult = parsed.parse(rigJson); parsedResult.failed())
        return parsedResult;
    auto rigged = makeProcessor();
    rigged->applyRig(parsed);
    const auto rigLevel = renderRmsDb(*rigged, finite);
    if (!finite)
        return juce::Result::fail("the fixture render isn't finite");

    auto* session = new juce::DynamicObject();
    session->setProperty("file", "session.bin");
    session->setProperty("currentRigName", source->getCurrentRigName());
    session->setProperty("params", paramsObject(*source, false));
    session->setProperty("renderRmsDb", sessionLevel);
    auto* rigInfo = new juce::DynamicObject();
    rigInfo->setProperty("file", "rig.json");
    rigInfo->setProperty("name", rig.name);
    rigInfo->setProperty("params", paramsObject(rig));
    rigInfo->setProperty("renderRmsDb", rigLevel);
    auto* expected = new juce::DynamicObject();
    expected->setProperty("version", currentVersion);
    expected->setProperty("generatedBy", "Tests/VersionFixtureTests.cpp (UMBRIEL_WRITE_VERSION_FIXTURES)");
    expected->setProperty("render", "3 s of plucked E1/A1/D2/G2 at 48 kHz, 512-sample blocks, RMS from 0.5 s, dBFS");
    expected->setProperty("levelToleranceDb", levelToleranceDb);
    expected->setProperty("session", juce::var(session));
    expected->setProperty("rig", juce::var(rigInfo));
    if (!folder.getChildFile("expected.json").replaceWithText(juce::JSON::toString(juce::var(expected)) + "\n"))
        return juce::Result::fail("can't write expected.json");
    return juce::Result::ok();
}

// "0.10.0" sorts after "0.9.0".
bool versionLess(const juce::String& a, const juce::String& b)
{
    const auto pa = juce::StringArray::fromTokens(a, ".", "");
    const auto pb = juce::StringArray::fromTokens(b, ".", "");
    for (int i = 0; i < juce::jmax(pa.size(), pb.size()); ++i)
    {
        const auto x = pa[i].getIntValue(), y = pb[i].getIntValue();
        if (x != y)
            return x < y;
    }
    return false;
}
} // namespace

class VersionFixtureTests : public juce::UnitTest
{
public:
    VersionFixtureTests() : juce::UnitTest("Umbriel Bass: Version fixtures", "VersionFixtures") {}

    void runTest() override
    {
        const auto writeTo = juce::SystemStats::getEnvironmentVariable("UMBRIEL_WRITE_VERSION_FIXTURES", {});
        if (writeTo.isNotEmpty())
        {
            beginTest("Writing this version's fixtures (UMBRIEL_WRITE_VERSION_FIXTURES)");
            const auto result = juce::File::isAbsolutePath(writeTo)
                                    ? writeFixtures(juce::File(writeTo).getChildFile(currentVersion))
                                    : juce::Result::fail("UMBRIEL_WRITE_VERSION_FIXTURES must be an absolute folder");
            expect(result.wasOk(), result.getErrorMessage());
        }

        beginTest("Every release has a fixture folder, the current version included");
        const auto folders = versionFolders();
        expect(!folders.empty(), "no fixture folders in " + versionsDir.getFullPathName());
        bool hasCurrent = false;
        for (const auto& f : folders)
            hasCurrent = hasCurrent || f.getFileName() == currentVersion;
        expect(hasCurrent, "no fixture folder for the CMake project version " + currentVersion
                               + " (RELEASING.md: generate one with UMBRIEL_WRITE_VERSION_FIXTURES)");

        beginTest("Preconditions: an uncalibrated processor, and the recorded settings are audible");
        {
            auto fresh = makeProcessor();
            expect(fresh->getActiveCalibration().profileId.isEmpty(), "a bass profile is active in the test run");
            bool finite = true;
            defaultLevelDb = renderRmsDb(*fresh, finite);
            expect(finite && defaultLevelDb > -60.0, "a default instance renders the test signal: " + juce::String(defaultLevelDb));
        }

        for (const auto& folder : folders)
            checkFolder(folder);

        scratchDirectory().deleteRecursively();
    }

private:
    double defaultLevelDb = 0.0;

    std::vector<juce::File> versionFolders() const
    {
        std::vector<juce::File> folders;
        for (const auto& f : versionsDir.findChildFiles(juce::File::findDirectories, false))
            folders.push_back(f);
        std::sort(folders.begin(), folders.end(),
                  [](const juce::File& a, const juce::File& b) { return versionLess(a.getFileName(), b.getFileName()); });
        return folders;
    }

    // Checks the recorded values (registry IDs are never renamed or removed, so every recorded ID must exist).
    void expectParams(UmbrielProcessor& processor, const juce::var& recorded, const juce::String& what)
    {
        const auto* object = recorded.getDynamicObject();
        expect(object != nullptr && object->getProperties().size() > 0, what + ": no recorded parameters");
        if (object == nullptr)
            return;
        for (const auto& property : object->getProperties())
        {
            const auto id = property.name.toString();
            const auto index = ids::indexOf(id.toRawUTF8());
            expect(index >= 0, what + ": recorded parameter " + id + " is gone from the registry");
            if (index < 0)
                continue;
            const auto& spec = ids::registry[(size_t) index];
            expectWithinAbsoluteError(parameterValue(processor, spec.id), (float) (double) property.value,
                                      tolerance(spec), what + ": " + id);
        }
    }

    void expectLevel(UmbrielProcessor& processor, const juce::var& recorded, const juce::String& what)
    {
        expect(recorded.isDouble() || recorded.isInt(), what + ": no recorded level");
        bool finite = true;
        const auto level = renderRmsDb(processor, finite);
        expect(finite, what + ": the render isn't finite");
        expectWithinAbsoluteError(level, (double) recorded, levelToleranceDb, what + ": render level (dBFS)");
        // A level check that would also pass with nothing restored proves nothing.
        expect(std::abs((double) recorded - defaultLevelDb) > 2.0 * levelToleranceDb,
               what + ": the recorded level is too close to a default instance's to prove the restore");
    }

    void checkFolder(const juce::File& folder)
    {
        const auto version = folder.getFileName();
        beginTest("Version " + version + ": session restores the recorded parameters and level");
        const auto expected = juce::JSON::parse(folder.getChildFile("expected.json"));
        expect(expected.isObject(), version + ": expected.json is missing or not JSON");
        if (!expected.isObject())
            return;
        expectEquals(expected["version"].toString(), version, "expected.json belongs to its folder");

        juce::MemoryBlock blob;
        const auto session = expected["session"];
        expect(folder.getChildFile(session["file"].toString()).loadFileAsData(blob) && blob.getSize() > 8,
               version + ": session file missing");
        {
            auto processor = makeProcessor();
            processor->setStateInformation(blob.getData(), (int) blob.getSize());
            expectParams(*processor, session["params"], version + " session");
            expectEquals(processor->getCurrentRigName(), session["currentRigName"].toString(), "current rig name");
            expectLevel(*processor, session["renderRmsDb"], version + " session");
        }

        beginTest("Version " + version + ": rig parses, applies and plays at the recorded level");
        {
            const auto rigInfo = expected["rig"];
            const auto text = folder.getChildFile(rigInfo["file"].toString()).loadFileAsString();
            state::Rig rig;
            const auto parsed = rig.parse(text);
            expect(text.isNotEmpty() && parsed.wasOk(), version + ": rig doesn't parse: " + parsed.getErrorMessage());
            expectEquals(rig.name, rigInfo["name"].toString(), "rig name");
            auto processor = makeProcessor();
            const auto applied = processor->applyRig(rig);
            expectEquals(applied.error, juce::String(), version + ": rig applies");
            expectParams(*processor, rigInfo["params"], version + " rig");
            expectLevel(*processor, rigInfo["renderRmsDb"], version + " rig");
        }
    }
};

static VersionFixtureTests versionFixtureTests;
