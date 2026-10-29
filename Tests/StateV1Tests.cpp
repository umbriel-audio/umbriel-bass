// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// State v1 (N5): the parameter registry, session schema and migrations, model references and rig JSON.
// Category "State". Fixtures live in Tests/fixtures/state/ (see the README there).

#include <cmath>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_cryptography/juce_cryptography.h>

#include "PluginProcessor.h"
#include "state/ParamIds.h"
#include "state/Rig.h"
#include "state/SessionState.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
namespace state = umbriel::state;
namespace params = umbriel::params;

const juce::File fixtures { UMBRIEL_STATE_FIXTURES };
const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
juce::File a2Model() { return exampleModels.getChildFile("A2.nam"); }
juce::File fixtureIr() { return fixtures.getChildFile("cab-ir-512.wav"); }

const juce::File& scratchDirectory()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-state-tests-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

std::unique_ptr<UmbrielProcessor> makeProcessor()
{
    auto processor = std::make_unique<UmbrielProcessor>();
    // Each processor gets an empty model store, so "missing" here means missing everywhere (the store's own
    // fallbacks are tested in Tests/ModelStoreTests.cpp).
    processor->getModelStore().setRoot(scratchDirectory().getChildFile("store-" + juce::Uuid().toDashedString()));
    processor->setRateAndBufferSizeDetails(48000.0, 512);
    processor->prepareToPlay(48000.0, 512);
    return processor;
}

void setParameter(UmbrielProcessor& processor, const juce::String& id, float plainValue)
{
    auto* parameter = processor.parameters.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(plainValue));
}

float parameterValue(UmbrielProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

juce::MemoryBlock saveState(UmbrielProcessor& processor)
{
    juce::MemoryBlock blob;
    processor.getStateInformation(blob);
    return blob;
}

void restoreState(UmbrielProcessor& processor, const juce::MemoryBlock& blob)
{
    processor.setStateInformation(blob.getData(), (int) blob.getSize());
}

// The processor's whole saved state as text, for "nothing changed" comparisons.
juce::String stateText(UmbrielProcessor& processor)
{
    const auto blob = saveState(processor);
    const auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
    return xml != nullptr ? xml->toString() : juce::String("<unreadable>");
}

juce::MemoryBlock blobFromXml(const juce::XmlElement& xml)
{
    juce::MemoryBlock blob;
    juce::AudioProcessor::copyXmlToBinary(xml, blob);
    return blob;
}

juce::String sha256Of(const juce::File& file) { return juce::SHA256(file).toHexString(); }

juce::MemoryBlock schema0Fixture()
{
    juce::MemoryBlock blob;
    fixtures.getChildFile("session-schema0.bin").loadFileAsData(blob);
    return blob;
}

bool rendersFiniteAudio(UmbrielProcessor& processor, double& rmsOut)
{
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    double sum = 0.0;
    bool finite = true;
    for (int block = 0; block < 40; ++block)
    {
        buffer.clear();
        for (int i = 0; i < 512; ++i)
            buffer.setSample(0, i, 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 41.2 * (block * 512 + i) / 48000.0));
        processor.processBlock(buffer, midi);
        for (int i = 0; i < 512; ++i)
        {
            const float s = buffer.getSample(0, i);
            finite = finite && std::isfinite(s);
            sum += (double) s * s;
        }
    }
    rmsOut = std::sqrt(sum / (40.0 * 512.0));
    return finite;
}
} // namespace

class StateV1Tests : public juce::UnitTest
{
public:
    StateV1Tests() : juce::UnitTest("Umbriel Bass: State v1", "State") {}

    void runTest() override
    {
        registryTests();
        schema0Tests();
        savedPathTests();
        referenceTests();
        robustnessTests();
        rigTests();
        scratchDirectory().deleteRecursively();
    }

private:
    void registryTests()
    {
        beginTest("Parameter registry matches the checked-in snapshot");
        {
            const auto snapshotFile = fixtures.getChildFile("param-registry-v1.txt");
            expect(snapshotFile.existsAsFile(), "missing " + snapshotFile.getFullPathName());

            juce::StringArray snapshot;
            for (const auto& line : juce::StringArray::fromLines(snapshotFile.loadFileAsString()))
                if (line.trim().isNotEmpty() && !line.startsWith("#"))
                    snapshot.add(line.trimEnd());
            juce::StringArray current;
            for (const auto& line : juce::StringArray::fromLines(params::describeRegistry()))
                if (line.isNotEmpty())
                    current.add(line);

            expectGreaterThan(snapshot.size(), 0, "empty snapshot");
            expectEquals(current.joinIntoString("\n"), snapshot.joinIntoString("\n"),
                         "Parameter IDs, ranges or defaults changed. IDs are never renamed, removed or reused.");
        }

        beginTest("Processor parameters are built from the registry");
        {
            UmbrielProcessor processor;
            const auto& all = processor.getParameters();
            expectEquals(all.size(), (int) params::registry.size());
            for (int i = 0; i < juce::jmin(all.size(), (int) params::registry.size()); ++i)
            {
                const auto& spec = params::registry[(size_t) i];
                auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(all[i]);
                expect(parameter != nullptr, spec.id);
                if (parameter == nullptr)
                    continue;
                expectEquals(parameter->getParameterID(), juce::String(spec.id));
                expectEquals(parameter->getVersionHint(), spec.versionHint, spec.id);
                expectEquals(parameter->getName(64), juce::String(spec.name));
                const auto& range = parameter->getNormalisableRange();
                expectWithinAbsoluteError(range.start, spec.minValue, 1.0e-6f, spec.id);
                expectWithinAbsoluteError(range.end, spec.maxValue, 1.0e-6f, spec.id);
                expectWithinAbsoluteError(parameter->convertFrom0to1(parameter->getDefaultValue()), spec.defaultValue,
                                          1.0e-4f, spec.id);
                if (spec.kind == params::Kind::floating)
                    expectEquals(parameter->getLabel(), juce::String(spec.unit), spec.id);
            }
        }
    }

    void schema0Tests()
    {
        beginTest("Schema 0 fixture (pre-v1 build) restores parameters and keeps its missing references");
        {
            const auto blob = schema0Fixture();
            expectGreaterThan((int) blob.getSize(), 8, "fixture missing");
            const auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
            expect(xml != nullptr && !xml->hasAttribute("schemaVersion"), "precondition: fixture is schema 0");
            const juce::String modelPath = xml != nullptr ? xml->getStringAttribute("modelPath") : juce::String();
            // A Windows path on every OS, so on macOS/Linux this also checks a session saved on another OS.
            expect(modelPath.substring(1, 3) == ":\\" && modelPath.endsWith("\\A2.nam"),
                   "precondition: the fixture holds a Windows path, got " + modelPath);
            expect(!(juce::File::isAbsolutePath(modelPath) && juce::File(modelPath).exists()),
                   "precondition: the fixture's capture folder no longer exists");

            auto processor = makeProcessor();
            restoreState(*processor, blob);
            expectWithinAbsoluteError(parameterValue(*processor, params::input), 6.0f, 1.0e-4f);
            expectWithinAbsoluteError(parameterValue(*processor, params::output), -3.5f, 1.0e-4f);
            expectEquals(parameterValue(*processor, params::normalize), 0.0f);
            expectEquals(parameterValue(*processor, params::quality), 1.0f);
            expectEquals(parameterValue(*processor, params::irEnabled), 0.0f);

            const auto amp = processor->getSlotReference(Slot::model);
            const auto cab = processor->getSlotReference(Slot::ir);
            expect(amp.status == state::SlotStatus::missing, "amp should be missing");
            expect(cab.status == state::SlotStatus::missing, "cab should be missing");
            expectEquals(amp.reference.path, modelPath);
            expectEquals(amp.reference.fileHint, juce::String("A2.nam"));
            expectEquals(cab.reference.fileHint, juce::String("cab-ir-512.wav"));
            expect(processor->getDescription(Slot::model).isEmpty(), "nothing should be playing in the amp slot");

            // Re-saved as schema 1 with the references intact.
            state::Session resaved;
            const auto again = saveState(*processor);
            expect(state::readBlob(again.getData(), (int) again.getSize(), resaved));
            expectEquals(resaved.loadedSchemaVersion, state::currentSchemaVersion);
            expectEquals(resaved.slots[state::ampSlot].path, modelPath);
            expectEquals(resaved.slots[state::cabSlot].fileHint, juce::String("cab-ir-512.wav"));
        }

        beginTest("Schema 0 fixture loads its model and IR when the files are where it says");
        {
            // The fixture's absolute paths only existed on the capture machine, so point them at the same files here.
            const auto xml = juce::AudioProcessor::getXmlFromBinary(schema0Fixture().getData(), (int) schema0Fixture().getSize());
            expect(xml != nullptr, "fixture unreadable");
            if (xml == nullptr)
                return;
            xml->setAttribute("modelPath", a2Model().getFullPathName());
            xml->setAttribute("irPath", fixtureIr().getFullPathName());

            auto processor = makeProcessor();
            restoreState(*processor, blobFromXml(*xml));
            expect(processor->getDescription(Slot::model).contains("A2.nam"), "model should load");
            expect(processor->getDescription(Slot::ir).contains("cab-ir-512.wav"), "IR should load");
            expectEquals(parameterValue(*processor, params::quality), 1.0f);

            const auto amp = processor->getSlotReference(Slot::model);
            expect(amp.status == state::SlotStatus::loaded);
            expectEquals(amp.reference.sha256, sha256Of(a2Model()), "restore should record the file's hash");
            expectEquals(processor->getSlotReference(Slot::ir).reference.sha256, sha256Of(fixtureIr()));
        }
    }

    void savedPathTests()
    {
        beginTest("File names come from saved paths the same way on every OS");
        {
            const std::pair<juce::String, juce::String> cases[] = {
                { "C:\\a\\b\\A2.nam", "A2.nam" },
                { "c:\\Models\\Bass Amp (Full).nam", "Bass Amp (Full).nam" },
                { "C:A2.nam", "A2.nam" },
                { "\\\\server\\share\\x.wav", "x.wav" },
                { "\\\\server\\share\\IRs\\x.wav", "x.wav" },
                { "//server/share/x.wav", "x.wav" },
                { "\\\\?\\C:\\long\\A2.nam", "A2.nam" },
                { "/Users/x/A2.nam", "A2.nam" },
                { "/home/x/.config/cab-ir-512.wav", "cab-ir-512.wav" },
                { "C:/Users/x\\Models/A2.nam", "A2.nam" },
                { "/Volumes/Bass\\Models/A2.nam", "A2.nam" },
                { "C:\\Models\\A2.nam\\", "A2.nam" },
                { "/Users/x/Models//", "Models" },
                { "A2.nam", "A2.nam" },
                { juce::String::fromUTF8("D:\\B\xc3\xa4sse\\\xc3\x84mp.nam"), juce::String::fromUTF8("\xc3\x84mp.nam") },
                { "C:\\", "" },
                { "C:", "" },
                { "/", "" },
                { "\\\\server\\share", "" },
                { "\\\\server\\share\\", "" },
                { "", "" },
            };
            for (const auto& [path, name] : cases)
                expectEquals(state::fileNameOfSavedPath(path), name, "path: " + path);
        }

        beginTest("A session saved on another OS keeps its paths and file names");
        {
            // Whichever OS runs this, one of the two paths is foreign to it.
            const juce::String posixPath("/Users/someone/Models/Bass A2.nam");
            const juce::String windowsPath("\\\\nas\\audio\\IRs\\8x10 cab.wav");
            juce::XmlElement xml("UmbrielBass"); // schema 0: no schemaVersion, just the loaded paths
            xml.setAttribute("modelPath", posixPath);
            xml.setAttribute("irPath", windowsPath);
            xml.createNewChildElement("PARAM")->setAttribute("id", params::input);

            state::Session session;
            const auto blob = blobFromXml(xml);
            expect(state::readBlob(blob.getData(), (int) blob.getSize(), session), "blob rejected");
            expectEquals(session.slots[state::ampSlot].path, posixPath);
            expectEquals(session.slots[state::ampSlot].fileHint, juce::String("Bass A2.nam"));
            expectEquals(session.slots[state::cabSlot].path, windowsPath);
            expectEquals(session.slots[state::cabSlot].fileHint, juce::String("8x10 cab.wav"));

            auto processor = makeProcessor();
            restoreState(*processor, blob);
            const auto amp = processor->getSlotReference(Slot::model);
            const auto cab = processor->getSlotReference(Slot::ir);
            expect(amp.status == state::SlotStatus::missing && cab.status == state::SlotStatus::missing,
                   "precondition: neither file exists here");
            expect(amp.reference == session.slots[state::ampSlot], "amp reference changed on restore");
            expect(cab.reference == session.slots[state::cabSlot], "cab reference changed on restore");

            // An older build on the other OS re-saved the session with a new model: its path's name wins.
            const auto saved = saveState(*processor);
            auto resaved = juce::AudioProcessor::getXmlFromBinary(saved.getData(), (int) saved.getSize());
            expect(resaved != nullptr, "re-saved blob unreadable");
            if (resaved == nullptr)
                return;
            resaved->setAttribute("modelPath", "E:\\Rigs\\Other Amp.nam");
            state::Session older;
            const auto olderBlob = blobFromXml(*resaved);
            expect(state::readBlob(olderBlob.getData(), (int) olderBlob.getSize(), older), "blob rejected");
            expectEquals(older.slots[state::ampSlot].path, juce::String("E:\\Rigs\\Other Amp.nam"));
            expectEquals(older.slots[state::ampSlot].fileHint, juce::String("Other Amp.nam"));
        }
    }

    void referenceTests()
    {
        beginTest("Saved references carry path, SHA-256 and file hint, and round-trip unchanged");
        {
            auto original = makeProcessor();
            expectEquals(original->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(original->loadFile(Slot::ir, fixtureIr()), juce::String());
            const auto blob = saveState(*original);

            state::Session session;
            expect(state::readBlob(blob.getData(), (int) blob.getSize(), session));
            expectEquals(session.slots[state::ampSlot].path, a2Model().getFullPathName());
            expectEquals(session.slots[state::ampSlot].sha256, sha256Of(a2Model()));
            expectEquals(session.slots[state::ampSlot].sha256.length(), 64);
            expectEquals(session.slots[state::ampSlot].fileHint, juce::String("A2.nam"));

            auto restored = makeProcessor();
            restoreState(*restored, blob);
            expect(restored->getSlotReference(Slot::model).status == state::SlotStatus::loaded);
            expectEquals(stateText(*restored), stateText(*original));
        }

        beginTest("Missing model keeps its reference, re-saves it unchanged and the chain keeps playing");
        {
            const auto movable = scratchDirectory().getChildFile("moved-away.nam");
            expect(a2Model().copyFileTo(movable), "precondition: copy model");

            auto original = makeProcessor();
            setParameter(*original, params::input, 3.0f);
            expectEquals(original->loadFile(Slot::model, movable), juce::String());
            expectEquals(original->loadFile(Slot::ir, fixtureIr()), juce::String());
            const auto blob = saveState(*original);
            original.reset();

            state::Session saved;
            expect(state::readBlob(blob.getData(), (int) blob.getSize(), saved));
            expect(movable.deleteFile() && !movable.exists(), "precondition: model file gone");

            auto restored = makeProcessor();
            restoreState(*restored, blob);
            const auto amp = restored->getSlotReference(Slot::model);
            expect(amp.status == state::SlotStatus::missing, "amp should report missing");
            expect(amp.reference == saved.slots[state::ampSlot], "missing reference should be kept as saved");
            expect(restored->getDescription(Slot::model).isEmpty(), "missing model must not play");
            expect(restored->getSlotReference(Slot::ir).status == state::SlotStatus::loaded);
            expectWithinAbsoluteError(parameterValue(*restored, params::input), 3.0f, 1.0e-4f);

            double level = 0.0;
            expect(rendersFiniteAudio(*restored, level), "output contains NaN/Inf");
            expectGreaterThan(level, 1.0e-3, "the chain (IR) should keep playing");

            // Saved twice more: the reference survives unchanged, and older builds see no loaded model.
            restoreState(*restored, saveState(*restored));
            const auto resaved = saveState(*restored);
            state::Session session;
            expect(state::readBlob(resaved.getData(), (int) resaved.getSize(), session));
            expect(session.slots[state::ampSlot] == saved.slots[state::ampSlot], "re-saved reference changed");
            const auto xml = juce::AudioProcessor::getXmlFromBinary(resaved.getData(), (int) resaved.getSize());
            expect(xml != nullptr && xml->getStringAttribute("modelPath").isEmpty());

            // Once the file is back, the same session loads it.
            expect(a2Model().copyFileTo(movable));
            auto later = makeProcessor();
            restoreState(*later, resaved);
            expect(later->getDescription(Slot::model).contains("moved-away.nam"), "model should load when it's back");
            expect(later->getSlotReference(Slot::model).status == state::SlotStatus::loaded);

            // Loading a different model replaces the reference.
            expectEquals(restored->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(restored->getSlotReference(Slot::model).reference.path, a2Model().getFullPathName());
            expect(restored->getSlotReference(Slot::model).status == state::SlotStatus::loaded);
        }

        beginTest("A referenced file that fails to load is kept as failed and doesn't leave the old model playing");
        {
            const auto broken = scratchDirectory().getChildFile("broken.nam");
            broken.replaceWithText("{ not a model");

            juce::XmlElement xml("UmbrielBass");
            xml.setAttribute("schemaVersion", 1);
            auto* slot = xml.createNewChildElement("Slot");
            slot->setAttribute("name", "amp");
            slot->setAttribute("path", broken.getFullPathName());
            slot->setAttribute("fileHint", "broken.nam");

            auto processor = makeProcessor();
            expectEquals(processor->loadFile(Slot::model, a2Model()), juce::String());
            restoreState(*processor, blobFromXml(xml));
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::failed);
            expectEquals(processor->getSlotReference(Slot::model).reference.path, broken.getFullPathName());
            expect(processor->getDescription(Slot::model).isEmpty(), "previous session's model kept playing");
        }

        beginTest("A restored missing reference is dropped once the user clears or replaces the slot");
        {
            const auto gone = scratchDirectory().getChildFile("cleared-by-user.nam");
            gone.deleteFile();
            juce::XmlElement xml("UmbrielBass");
            xml.setAttribute("schemaVersion", 1);
            xml.setAttribute("modelPath", "");
            xml.setAttribute("irPath", "");
            for (const auto& [name, path] : { std::pair { "amp", gone.getFullPathName() },
                                              std::pair { "cab", gone.withFileExtension("wav").getFullPathName() } })
            {
                auto* slot = xml.createNewChildElement("Slot");
                slot->setAttribute("name", name);
                slot->setAttribute("path", path);
                slot->setAttribute("fileHint", juce::File(path).getFileName());
                slot->setAttribute("mirroredPath", "");
            }
            const auto missingSession = blobFromXml(xml);

            const auto savedSlots = [this](UmbrielProcessor& processor)
            {
                const auto blob = saveState(processor);
                state::Session session;
                expect(state::readBlob(blob.getData(), (int) blob.getSize(), session), "saved blob unreadable");
                return session.slots;
            };

            // Clear on the already-empty slot, with no save in between.
            auto processor = makeProcessor();
            restoreState(*processor, missingSession);
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::missing, "precondition");
            expect(processor->getSlotReference(Slot::ir).status == state::SlotStatus::missing, "precondition");
            processor->clear(Slot::model);
            processor->clear(Slot::ir);
            auto slots = savedSlots(*processor);
            expect(slots[state::ampSlot].isEmpty(), "cleared amp still saved as " + slots[state::ampSlot].path);
            expect(slots[state::cabSlot].isEmpty(), "cleared cab still saved as " + slots[state::cabSlot].path);
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::empty);

            // Load another model, then clear, again with no save in between.
            auto other = makeProcessor();
            restoreState(*other, missingSession);
            expect(other->getSlotReference(Slot::model).status == state::SlotStatus::missing, "precondition");
            expectEquals(other->loadFile(Slot::model, a2Model()), juce::String());
            other->clear(Slot::model);
            slots = savedSlots(*other);
            expect(slots[state::ampSlot].isEmpty(), "load + clear still saved " + slots[state::ampSlot].path);

            // Without the clear, the loaded model replaces the missing reference.
            restoreState(*other, missingSession);
            expectEquals(other->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(savedSlots(*other)[state::ampSlot].path, a2Model().getFullPathName());

            // The cleared session doesn't bring the model back once its file reappears.
            const auto cleared = saveState(*processor);
            expect(a2Model().copyFileTo(gone), "precondition: file reappears");
            auto reopened = makeProcessor();
            restoreState(*reopened, cleared);
            expect(reopened->getDescription(Slot::model).isEmpty(), "a model the user cleared came back");
            gone.deleteFile();
        }

        beginTest("A session re-saved by an older build keeps that build's slot changes");
        {
            const auto replacement = scratchDirectory().getChildFile("loaded-by-older-build.nam");
            expect(a2Model().copyFileTo(replacement), "precondition: copy model");

            auto original = makeProcessor();
            expectEquals(original->loadFile(Slot::model, a2Model()), juce::String());
            expectEquals(original->loadFile(Slot::ir, fixtureIr()), juce::String());
            const auto blob = saveState(*original);

            // A schema-0 build restores the whole tree, then re-saves it with only modelPath/irPath updated.
            const auto resavedByOlderBuild = [&blob](const juce::String& modelPath)
            {
                auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
                jassert(xml != nullptr);
                xml->setAttribute("modelPath", modelPath);
                return blobFromXml(*xml);
            };

            auto processor = makeProcessor();
            restoreState(*processor, resavedByOlderBuild(replacement.getFullPathName()));
            expect(processor->getDescription(Slot::model).contains("loaded-by-older-build.nam"),
                   "older build's model replaced by: " + processor->getDescription(Slot::model));
            expectEquals(processor->getSlotReference(Slot::model).reference.path, replacement.getFullPathName());
            expect(processor->getDescription(Slot::ir).contains("cab-ir-512.wav"), "untouched slot should load");

            restoreState(*processor, resavedByOlderBuild({}));
            expect(processor->getDescription(Slot::model).isEmpty(),
                   "older build's clear undone: " + processor->getDescription(Slot::model));
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::empty);

            // Unchanged by the older build: the reference (with its hash) is used as saved.
            restoreState(*processor, resavedByOlderBuild(a2Model().getFullPathName()));
            expectEquals(processor->getSlotReference(Slot::model).reference.sha256, sha256Of(a2Model()));
            replacement.deleteFile();
        }
    }

    void robustnessTests()
    {
        beginTest("Unknown future schema loads what it knows");
        {
            auto source = makeProcessor();
            setParameter(*source, params::output, -6.0f);
            setParameter(*source, params::quality, 1.0f);
            expectEquals(source->loadFile(Slot::ir, fixtureIr()), juce::String());
            const auto blob = saveState(*source);
            auto xml = juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
            expect(xml != nullptr);
            if (xml == nullptr)
                return;
            xml->setAttribute("schemaVersion", 99);
            xml->setAttribute("somethingNew", "x");
            xml->createNewChildElement("FutureBlock")->setAttribute("value", 1.0);
            auto* future = xml->createNewChildElement("PARAM");
            future->setAttribute("id", "futureKnob");
            future->setAttribute("value", 7.0);
            auto* diSlot = xml->createNewChildElement("Slot");
            diSlot->setAttribute("name", "di");
            diSlot->setAttribute("path", "C:/nowhere/di.nam");

            auto processor = makeProcessor();
            restoreState(*processor, blobFromXml(*xml));
            expectWithinAbsoluteError(parameterValue(*processor, params::output), -6.0f, 1.0e-4f);
            expectEquals(parameterValue(*processor, params::quality), 1.0f);
            expect(processor->getDescription(Slot::ir).contains("cab-ir-512.wav"), "known slot should load");
        }

        beginTest("Out-of-range and malformed values are clamped or defaulted");
        {
            juce::XmlElement xml("UmbrielBass");
            const auto addParam = [&xml](const char* id, const juce::String& value)
            {
                auto* p = xml.createNewChildElement("PARAM");
                p->setAttribute("id", id);
                p->setAttribute("value", value);
            };
            addParam(params::input, "1000");
            addParam(params::output, "nan");
            addParam(params::quality, "7");

            auto processor = makeProcessor();
            restoreState(*processor, blobFromXml(xml));
            expectWithinAbsoluteError(parameterValue(*processor, params::input), 24.0f, 1.0e-4f);
            const float output = parameterValue(*processor, params::output);
            expect(std::isfinite(output) && output >= -40.0f && output <= 12.0f);
            expectEquals(parameterValue(*processor, params::quality), 1.0f);
            expectEquals(parameterValue(*processor, params::normalize), 1.0f, "missing parameter takes its default");
        }

        beginTest("Corrupt, truncated and foreign blobs keep the current state and never crash");
        {
            // References to files that don't exist keep each restore cheap.
            juce::XmlElement xml("UmbrielBass");
            xml.setAttribute("schemaVersion", 1);
            for (const auto& [id, value] : { std::pair { params::input, 5.0f }, std::pair { params::output, -2.0f },
                                             std::pair { params::quality, 1.0f } })
            {
                auto* p = xml.createNewChildElement("PARAM");
                p->setAttribute("id", id);
                p->setAttribute("value", value);
            }
            for (const char* name : { "amp", "cab" })
            {
                auto* s = xml.createNewChildElement("Slot");
                s->setAttribute("name", name);
                s->setAttribute("path", scratchDirectory().getChildFile(juce::String("gone-") + name + ".nam").getFullPathName());
                s->setAttribute("sha256", juce::String::repeatedString("ab", 32));
                s->setAttribute("fileHint", juce::String("gone-") + name + ".nam");
            }
            const auto good = blobFromXml(xml);

            auto processor = makeProcessor();
            restoreState(*processor, good);
            const auto baseline = stateText(*processor);
            expect(processor->getSlotReference(Slot::model).status == state::SlotStatus::missing, "precondition");
            expectWithinAbsoluteError(parameterValue(*processor, params::input), 5.0f, 1.0e-4f, "precondition");

            // Every truncation: either rejected, or (only the trailing terminator cut) the same state.
            int truncationsChanged = 0;
            for (size_t length = 0; length < good.getSize(); ++length)
            {
                processor->setStateInformation(good.getData(), (int) length);
                if (stateText(*processor) != baseline)
                {
                    ++truncationsChanged;
                    logMessage("Truncated to " + juce::String((int) length) + " of " + juce::String((int) good.getSize())
                               + " bytes and accepted");
                    restoreState(*processor, good);
                }
            }
            expectEquals(truncationsChanged, 0, "a truncated blob changed the state");

            // Foreign or garbage data.
            processor->setStateInformation(nullptr, 0);
            processor->setStateInformation(nullptr, 100);
            juce::Random random(0x5eed);
            for (int size : { 1, 7, 8, 9, 64, 4096 })
            {
                juce::MemoryBlock garbage((size_t) size);
                random.fillBitsRandomly(garbage.getData(), garbage.getSize());
                processor->setStateInformation(garbage.getData(), size);
            }
            juce::XmlElement foreign("SomeOtherPlugin");
            foreign.setAttribute("modelPath", a2Model().getFullPathName());
            restoreState(*processor, blobFromXml(foreign));
            expectEquals(stateText(*processor), baseline, "foreign or garbage data changed the state");

            // Mutated blobs: rejected ones change nothing; accepted ones leave every parameter in range.
            int rejected = 0, accepted = 0;
            for (int iteration = 0; iteration < 400; ++iteration)
            {
                juce::MemoryBlock mutated(good);
                auto* bytes = static_cast<juce::uint8*>(mutated.getData());
                const int edits = 1 + random.nextInt(6);
                for (int e = 0; e < edits; ++e)
                {
                    const int position = random.nextInt((int) mutated.getSize());
                    switch (random.nextInt(4))
                    {
                        case 0: bytes[position] = (juce::uint8) random.nextInt(256); break;
                        case 1: bytes[position] ^= (juce::uint8) (1 << random.nextInt(8)); break;
                        case 2: bytes[position] = (juce::uint8) "<>\"=/ 0-9e."[random.nextInt(11)]; break;
                        default: mutated.removeSection((size_t) position, (size_t) random.nextInt(8)); break;
                    }
                    bytes = static_cast<juce::uint8*>(mutated.getData());
                }

                const bool parses = state::parseBlob(mutated.getData(), (int) mutated.getSize()).isValid();
                processor->setStateInformation(mutated.getData(), (int) mutated.getSize());
                if (!parses)
                {
                    ++rejected;
                    if (stateText(*processor) != baseline)
                    {
                        expect(false, "rejected blob changed the state (iteration " + juce::String(iteration) + ")");
                        restoreState(*processor, good);
                    }
                    continue;
                }

                ++accepted;
                for (const auto& spec : params::registry)
                {
                    const float v = parameterValue(*processor, spec.id);
                    expect(std::isfinite(v) && v >= spec.minValue && v <= spec.maxValue,
                           juce::String(spec.id) + " out of range after mutation " + juce::String(iteration));
                }
                restoreState(*processor, good);
            }
            logMessage("Mutated blobs: " + juce::String(rejected) + " rejected, " + juce::String(accepted) + " accepted");
            expectGreaterThan(rejected, 0, "fuzzing should hit the rejection path");

            double level = 0.0;
            expect(rendersFiniteAudio(*processor, level), "output contains NaN/Inf after fuzzing");
        }
    }

    void rigTests()
    {
        beginTest("Rig JSON round-trips in physical units");
        {
            state::Rig rig;
            rig.params[0] = 6.5f;  // input
            rig.params[1] = -3.3f; // output
            rig.params[2] = 0.0f;  // normalize
            rig.params[3] = 1.0f;  // quality: Lite
            rig.slots[state::ampSlot] = { "file", sha256Of(a2Model()), "A2.nam", "Example A2" };
            rig.credits.add(juce::var("Model: NAM example"));

            const auto json = rig.toJson();
            const auto parsedVar = juce::JSON::parse(json);
            expectEquals(parsedVar["format"].toString(), juce::String("umbriel-bass-rig"));
            expectEquals((int) parsedVar["version"], 1);
            expectEquals((double) parsedVar["params"]["input"], 6.5);
            expectEquals((double) parsedVar["params"]["output"], -3.3, "physical units, without float noise");
            expect(parsedVar["params"]["normalize"].isBool() && !(bool) parsedVar["params"]["normalize"]);
            expectEquals(parsedVar["params"]["quality"].toString(), juce::String("Lite"));
            expectEquals(parsedVar["slots"]["cab"]["source"].toString(), juce::String("none"));

            state::Rig back;
            expect(back.parse(json).wasOk());
            for (size_t i = 0; i < params::registry.size(); ++i)
                expectWithinAbsoluteError(back.params[i], rig.params[i], 1.0e-4f, params::registry[i].id);
            expectEquals(back.slots[state::ampSlot].sha256, rig.slots[state::ampSlot].sha256);
            expectEquals(back.slots[state::ampSlot].fileHint, juce::String("A2.nam"));
            expectEquals(back.slots[state::ampSlot].title, juce::String("Example A2"));
            expectEquals(back.credits.size(), 1);
            expectEquals(back.toJson(), json, "re-save should be stable");
        }

        beginTest("Rig JSON keeps unknown keys and defaults missing ones");
        {
            const juce::String json = R"({
                "format": "umbriel-bass-rig", "version": 1, "minAppVersion": "0.7.0",
                "futureTop": { "nested": [1, 2, 3] },
                "params": { "input": 30, "quality": "lite", "xover_hz": 180, "irEnabled": "yes" },
                "slots": { "amp": { "source": "tone3000", "tone_id": 42, "sha256": "abc", "title": "Some amp" },
                           "di": { "source": "file" } },
                "credits": [ { "name": "A creator", "license": "CC-BY" } ]
            })";
            state::Rig rig;
            const auto result = rig.parse(json);
            expect(result.wasOk(), result.getErrorMessage());
            expectEquals(rig.params[0], 24.0f, "out-of-range input should clamp");
            expectEquals(rig.params[1], 0.0f, "missing output takes its default");
            expectEquals(rig.params[3], 1.0f, "choice names match case-insensitively");
            expectEquals(rig.params[4], 1.0f, "wrong type takes the default");
            expectEquals(rig.slots[state::ampSlot].source, juce::String("tone3000"));
            expectEquals(rig.slots[state::cabSlot].source, juce::String("none"), "missing slot defaults to none");

            const auto saved = juce::JSON::parse(rig.toJson());
            expectEquals(saved["minAppVersion"].toString(), juce::String("0.7.0"));
            expectEquals(saved["futureTop"]["nested"].size(), 3);
            expectEquals((int) saved["params"]["xover_hz"], 180);
            expectEquals((int) saved["slots"]["amp"]["tone_id"], 42);
            expectEquals(saved["slots"]["di"]["source"].toString(), juce::String("file"));
            expectEquals(saved["credits"][0]["license"].toString(), juce::String("CC-BY"));
            expectEquals((double) saved["params"]["input"], 24.0);
            expectEquals((double) saved["params"]["output"], 0.0, "missing keys are written with their defaults");
        }

        beginTest("Rig JSON rejects foreign, newer and data-embedding documents");
        {
            const juce::String longData = juce::String::repeatedString("QUJD", 2000);
            const juce::StringArray bad {
                "not json",
                "[1, 2]",
                R"({ "format": "something-else", "version": 1 })",
                R"({ "format": "umbriel-bass-rig" })",
                R"({ "format": "umbriel-bass-rig", "version": 2 })",
                R"({ "format": "umbriel-bass-rig", "version": 1.5 })",
                R"({ "format": "umbriel-bass-rig", "version": 1, "slots": { "amp": { "data": ")" + longData + R"(" } } })",
            };
            for (const auto& json : bad)
            {
                state::Rig rig;
                rig.params[0] = 2.0f;
                expect(rig.parse(json).failed(), "should reject: " + json.substring(0, 80));
                expectEquals(rig.params[0], 2.0f, "a rejected rig must leave the rig unchanged");
            }
        }
    }
};

static StateV1Tests stateV1Tests;
