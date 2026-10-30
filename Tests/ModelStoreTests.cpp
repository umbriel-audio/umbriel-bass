// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Local model store and missing-model placeholders (N16): content-addressed store, resolution on restore
// (path -> store -> changed -> missing), relink, opt-in embedding. Category "ModelStore".

#include <cmath>
#include <cstdlib>
#include <map>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_cryptography/juce_cryptography.h>

#include "PluginProcessor.h"
#include "state/ModelStore.h"
#include "state/SessionState.h"

namespace
{
using Slot = UmbrielProcessor::Slot;
namespace state = umbriel::state;
namespace params = umbriel::params;
using state::ModelOrigin;
using state::ModelStore;
using state::SlotStatus;

// Every processor this test binary creates, and the shipped VST3/CLAP/standalone it hosts (they read the same
// environment, the standalone as a child process), keeps its model store in a per-run temporary folder, never in
// the user's real app data. Set at static-initialisation time, before main() creates anything.
struct TestRunModelStore
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-model-store-" + juce::Uuid().toDashedString());

    TestRunModelStore()
    {
#if JUCE_WINDOWS
        _wputenv_s(L"UMBRIEL_BASS_MODEL_STORE", dir.getFullPathName().toWideCharPointer());
#else
        setenv("UMBRIEL_BASS_MODEL_STORE", dir.getFullPathName().toRawUTF8(), 1);
#endif
    }
    ~TestRunModelStore() { dir.deleteRecursively(); }
};
const TestRunModelStore testRunModelStore;

const juce::File exampleModels { UMBRIEL_EXAMPLE_MODELS };
const juce::File stateFixtures { UMBRIEL_STATE_FIXTURES };
juce::File a2Model() { return exampleModels.getChildFile("A2.nam"); }
juce::File otherModel() { return exampleModels.getChildFile("wavenet.nam"); }
juce::File fixtureIr() { return stateFixtures.getChildFile("cab-ir-512.wav"); }

const juce::File& scratch()
{
    static const auto dir = []
    {
        auto d = juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile("umbriel-modelstore-tests-" + juce::Uuid().toDashedString());
        d.createDirectory();
        return d;
    }();
    return dir;
}

// A store folder that doesn't exist yet.
juce::File freshRoot() { return scratch().getChildFile("store-" + juce::Uuid().toDashedString()); }

// session-schema1.bin was recorded against A2.nam checked out with CRLF line endings (its SHA-256 below). Checkouts
// differ by platform, so rebuild exactly those bytes rather than depend on how A2.nam was checked out here.
const juce::String a2RecordedSha { "27852034f4d6fb2923f4b9cc40a1bf79f7c0c5f6745156f25886f06edcd808e9" };
juce::File a2AsRecorded()
{
    const auto file = scratch().getChildFile("recorded").getChildFile("A2.nam");
    if (!file.existsAsFile())
    {
        file.getParentDirectory().createDirectory();
        const auto text = a2Model().loadFileAsString().replace("\r\n", "\n").replace("\n", "\r\n");
        file.replaceWithData(text.toRawUTF8(), text.getNumBytesAsUTF8());
    }
    return file;
}

juce::File copyTo(const juce::File& source, const juce::String& name)
{
    auto dir = scratch().getChildFile("files-" + juce::Uuid().toDashedString());
    dir.createDirectory();
    const auto target = dir.getChildFile(name);
    source.copyFileTo(target);
    return target;
}

std::unique_ptr<UmbrielProcessor> makeProcessor(const juce::File& storeRoot)
{
    auto processor = std::make_unique<UmbrielProcessor>();
    processor->getModelStore().setRoot(storeRoot);
    processor->setRateAndBufferSizeDetails(48000.0, 512);
    processor->prepareToPlay(48000.0, 512);
    return processor;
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

std::unique_ptr<juce::XmlElement> xmlOf(const juce::MemoryBlock& blob)
{
    return juce::AudioProcessor::getXmlFromBinary(blob.getData(), (int) blob.getSize());
}

juce::MemoryBlock blobFromXml(const juce::XmlElement& xml)
{
    juce::MemoryBlock blob;
    juce::AudioProcessor::copyXmlToBinary(xml, blob);
    return blob;
}

int countEmbedded(const juce::MemoryBlock& blob)
{
    int count = 0;
    if (const auto xml = xmlOf(blob))
        for (auto* slot : xml->getChildWithTagNameIterator("Slot"))
            count += slot->getChildByName("Embedded") != nullptr ? 1 : 0;
    return count;
}

state::ModelReference savedReference(const juce::MemoryBlock& blob, int slot)
{
    state::Session session;
    state::readBlob(blob.getData(), (int) blob.getSize(), session);
    return session.slots[(size_t) slot];
}

// RMS of 40 blocks of a low E through the processor; false if any sample isn't finite.
bool render(UmbrielProcessor& processor, double& rms)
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
    rms = std::sqrt(sum / (40.0 * 512.0));
    return finite;
}

// name -> size, for every file under a folder.
std::map<juce::String, juce::int64> listing(const juce::File& dir)
{
    std::map<juce::String, juce::int64> result;
    if (dir.isDirectory())
        for (const auto& entry : juce::RangedDirectoryIterator(dir, true, "*", juce::File::findFiles))
            result[entry.getFile().getRelativePathFrom(dir)] = entry.getFile().getSize();
    return result;
}

juce::File writeBytes(const juce::String& name, const void* data, size_t size)
{
    auto dir = scratch().getChildFile("files-" + juce::Uuid().toDashedString());
    dir.createDirectory();
    const auto file = dir.getChildFile(name);
    file.replaceWithData(data, size);
    return file;
}
} // namespace

class ModelStoreTests : public juce::UnitTest
{
public:
    ModelStoreTests() : juce::UnitTest("Umbriel Bass: Model store", "ModelStore") {}

    void runTest() override
    {
        storeTests();
        resolutionTests();
        relinkTests();
        embeddingTests();
        fixtureTests();
        isolationTests();
        scratch().deleteRecursively();
    }

private:
    void storeTests()
    {
        beginTest("Import names entries by SHA-256 (known vector) and is idempotent");
        {
            ModelStore store(freshRoot());
            const auto file = writeBytes("vector.nam", "abc", 3);
            const auto first = store.importFile(file);
            const juce::String abc("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
            expect(first.ok(), first.error);
            expectEquals(first.sha256, abc);
            expectEquals(first.file.getFileName(), abc + ".nam");
            expect(!first.wasAlreadyStored);
            expectEquals(first.source, juce::String(state::sources::local));
            expectEquals(store.find(abc).getFullPathName(), first.file.getFullPathName());

            const auto modified = first.file.getLastModificationTime();
            const auto again = store.importFile(copyTo(file, "renamed copy.nam"));
            expect(again.ok() && again.wasAlreadyStored, "a second import of the same bytes must reuse the entry");
            expectEquals(again.file.getFullPathName(), first.file.getFullPathName());
            expect(first.file.getLastModificationTime() == modified, "an intact entry must not be rewritten");
            expectEquals((int) listing(store.getRoot()).size(), 2, "one entry plus index.json");

            const auto info = store.info(abc);
            expectEquals(info.originalName, juce::String("vector.nam"), "the first name is kept");
            expectEquals(info.source, juce::String(state::sources::local));
            expect(info.imported.toMilliseconds() > 0, "import time recorded");
            // A2.nam's bytes depend on the checkout's line endings, so compare with the hash of the bytes as read.
            juce::MemoryBlock a2Bytes;
            expect(a2Model().loadFileAsData(a2Bytes) && a2Bytes.getSize() > 1000, "precondition: A2.nam readable");
            expectEquals(ModelStore::hashFile(a2Model()), juce::SHA256(a2Bytes).toHexString());
        }

        beginTest("Import refuses other file types, empty and oversized files; find refuses malformed hashes");
        {
            ModelStore store(freshRoot());
            expect(!store.importFile(writeBytes("notes.txt", "abc", 3)).ok());
            expect(!store.importFile(writeBytes("empty.nam", "", 0)).ok());
            const auto big = scratch().getChildFile("too-big.wav");
            {
                juce::FileOutputStream out(big);
                juce::MemoryBlock chunk(1024 * 1024, true);
                for (int i = 0; i < 16; ++i)
                    out.write(chunk.getData(), chunk.getSize());
                out.writeByte(0);
            }
            expectEquals(big.getSize(), ModelStore::maxFileBytes + 1, "precondition: one byte over the cap");
            expect(!store.importFile(big).ok(), "the store cap must match the loader's");
            expect(listing(store.getRoot()).empty(), "nothing stored");
            expect(store.find("../../index").getFullPathName().isEmpty());
            expect(store.find("BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD") == juce::File());
            expect(!store.importBytes(juce::MemoryBlock("abc", 3), ".nam", "x.nam", state::sources::local,
                                      juce::String::repeatedString("0", 64)).ok(),
                   "bytes that don't match their expected hash must be refused");
        }

        beginTest("An interrupted import leaves no entry, and a leftover partial entry is ignored and repaired");
        {
            ModelStore store(freshRoot());
            const auto sha = ModelStore::hashFile(a2Model());
            store.failNextImportBeforeRenameForTesting();
            const auto failed = store.importFile(a2Model());
            expect(!failed.ok(), "precondition: the simulated failure happened");
            expect(!store.getRoot().getChildFile(sha + ".nam").exists(), "no entry may appear under the final name");
            int leftovers = 0;
            for (const auto& [name, size] : listing(store.getRoot()))
                leftovers += name.endsWith(".part") ? 1 : 0;
            expectEquals(leftovers, 1, "precondition: the simulated crash left its temporary file");
            expect(store.find(sha) == juce::File());

            const auto retried = store.importFile(a2Model());
            expect(retried.ok() && !retried.wasAlreadyStored, retried.error);
            expectEquals(store.find(sha).getFullPathName(), store.getRoot().getChildFile(sha + ".nam").getFullPathName());

            // A crash in a non-atomic writer would leave a truncated file under the final name.
            juce::MemoryBlock bytes;
            a2Model().loadFileAsData(bytes);
            const auto entry = store.getRoot().getChildFile(sha + ".nam");
            entry.replaceWithData(bytes.getData(), bytes.getSize() / 2);
            expect(store.find(sha) == juce::File(), "a truncated entry must be ignored");
            const auto repaired = store.importFile(a2Model());
            expect(repaired.ok() && !repaired.wasAlreadyStored, "a damaged entry must be rewritten");
            expectEquals(entry.getSize(), a2Model().getSize());
            expectEquals(store.find(sha).getFullPathName(), entry.getFullPathName());
        }

        beginTest("A tampered entry is ignored, and a corrupt index is tolerated and rewritten");
        {
            const auto root = freshRoot();
            ModelStore store(root);
            const auto original = copyTo(a2Model(), "Tampered.nam");
            const auto imported = store.importFile(original);
            expect(imported.ok(), imported.error);
            auto bytes = juce::MemoryBlock();
            imported.file.loadFileAsData(bytes);
            static_cast<char*>(bytes.getData())[bytes.getSize() / 2] ^= 0x20; // same size, one byte changed
            imported.file.replaceWithData(bytes.getData(), bytes.getSize());
            expect(store.find(imported.sha256) == juce::File(), "a tampered entry must be ignored");

            // The session's file moved and the store copy is tampered: the slot is missing, not playing the copy.
            auto processor = makeProcessor(root);
            expectEquals(processor->loadFile(Slot::model, original), juce::String());
            imported.file.replaceWithData(bytes.getData(), bytes.getSize()); // loadFile repaired it; tamper again
            const auto blob = saveState(*processor);
            expect(original.deleteFile(), "precondition: original gone");
            auto restored = makeProcessor(root);
            restoreState(*restored, blob);
            expect(restored->getSlotStatus(Slot::model).status == SlotStatus::missing, "tampered copy must not load");

            root.getChildFile("index.json").replaceWithText("{ \"format\": \"umbriel-bass-model-index\", \"models\": 5 ");
            expect(store.info(imported.sha256).originalName.isEmpty(), "a corrupt index reads as empty");
            const auto other = store.importFile(copyTo(otherModel(), "Other.nam"));
            expect(other.ok(), other.error);
            juce::var parsed;
            expect(juce::JSON::parse(root.getChildFile("index.json").loadFileAsString(), parsed).wasOk(),
                   "index rewritten as valid JSON");
            expectEquals(store.info(other.sha256).originalName, juce::String("Other.nam"));
        }

        beginTest("A non-local source survives a lost or corrupt index, and an unknown source is never made local");
        {
            const auto root = freshRoot();
            ModelStore store(root);
            const auto downloaded = copyTo(a2Model(), "Download.nam");
            const auto marked = store.importFile(downloaded, state::sources::tone3000);
            expect(marked.ok() && marked.source == state::sources::tone3000, marked.error);

            // Another instance read the index before this import and wrote it back without the entry.
            root.getChildFile("index.json")
                .replaceWithText("{ \"format\": \"umbriel-bass-model-index\", \"version\": 1, \"models\": {} }");
            expectEquals(store.info(marked.sha256).source, juce::String(state::sources::tone3000),
                         "a lost index update must not lose the TONE3000 source");
            expectEquals(store.importFile(downloaded).source, juce::String(state::sources::tone3000),
                         "loaded again from disk, it must stay TONE3000");
            root.getChildFile("index.json").replaceWithText("{ not json");
            expectEquals(store.info(marked.sha256).source, juce::String(state::sources::tone3000),
                         "a corrupt index must not lose the TONE3000 source");

            // A source a newer build wrote is kept as written (so it isn't embedded), never downgraded to local.
            const auto future = copyTo(otherModel(), "Future.nam");
            const auto unknown = store.importFile(future, "future-store");
            expectEquals(unknown.source, juce::String("future-store"));
            expectEquals(store.importFile(future).source, juce::String("future-store"), "an unknown source is sticky");
            expectEquals(store.info(unknown.sha256).source, juce::String("future-store"));

            auto processor = makeProcessor(root);
            processor->setEmbedModelsInSession(true);
            expectEquals(processor->loadFile(Slot::model, future), juce::String());
            expectEquals(processor->getSlotStatus(Slot::model).source, juce::String("future-store"));
            expectEquals(countEmbedded(saveState(*processor)), 0, "a file of unknown source must not be embedded");
        }

        beginTest("The store works under a non-ASCII folder");
        {
            const auto root = scratch().getChildFile(juce::String(juce::CharPointer_UTF8("J\xc3\xbcrgen \xe6\x97\xa5\xe6\x9c\xac")))
                                  .getChildFile("store");
            expect(scratch().getChildFile(juce::String(juce::CharPointer_UTF8("J\xc3\xbcrgen \xe6\x97\xa5\xe6\x9c\xac"))).createDirectory());
            ModelStore store(root);
            const auto imported = store.importFile(a2Model(), state::sources::tone3000);
            expect(imported.ok(), imported.error);
            expectEquals(store.find(imported.sha256).getFullPathName(), root.getChildFile(imported.sha256 + ".nam").getFullPathName());
            expectEquals(store.info(imported.sha256).source, juce::String(state::sources::tone3000));
        }
    }

    void resolutionTests()
    {
        beginTest("A moved original resolves from the store; its reference is saved again unchanged");
        {
            const auto root = freshRoot();
            const auto original = copyTo(a2Model(), "My Amp.nam");
            auto first = makeProcessor(root);
            expectEquals(first->loadFile(Slot::model, original), juce::String());
            const auto blob = saveState(*first);
            const auto saved = savedReference(blob, state::ampSlot);
            expectEquals(saved.sha256, ModelStore::hashFile(a2Model()));
            expect(original.deleteFile() && !original.exists(), "precondition: original moved away");

            auto restored = makeProcessor(root);
            restoreState(*restored, blob);
            const auto status = restored->getSlotStatus(Slot::model);
            expect(status.status == SlotStatus::loaded, "should load from the store");
            expect(status.origin == ModelOrigin::store);
            expectEquals(status.displayName, juce::String("My Amp.nam"));
            expectEquals(status.originalPath, original.getFullPathName());
            expect(restored->getDescription(Slot::model).startsWith("My Amp.nam"), restored->getDescription(Slot::model));
            double rms = 0.0;
            expect(render(*restored, rms) && rms > 1.0e-3, "should play");
            expect(savedReference(saveState(*restored), state::ampSlot) == saved, "reference must be saved unchanged");

            // A Quality switch reloads the store copy and keeps the reference (path, origin).
            auto* quality = restored->parameters.getParameter(params::quality);
            quality->setValueNotifyingHost(quality->convertTo0to1(1.0f));
            restored->syncQualityToModel();
            expectEquals(restored->getAppliedQuality(), 1, "precondition: switched to Lite");
            const auto afterSwitch = restored->getSlotStatus(Slot::model);
            expect(afterSwitch.origin == ModelOrigin::store, "a Quality switch must keep the slot's origin");
            expectEquals(afterSwitch.originalPath, original.getFullPathName(), "a Quality switch must keep the reference");

            // A rig's reference carries only the hash.
            auto rig = makeProcessor(root);
            state::ModelReference hashOnly;
            hashOnly.sha256 = saved.sha256;
            hashOnly.fileHint = "My Amp.nam";
            expect(rig->loadReference(Slot::model, hashOnly) == SlotStatus::loaded, "hash-only reference from the store");
        }

        beginTest("Missing everywhere: placeholder status, reference kept across save/load, the chain keeps playing");
        {
            const auto root = freshRoot();
            const auto original = copyTo(a2Model(), "Gone.nam");
            auto first = makeProcessor(root);
            expectEquals(first->loadFile(Slot::model, original), juce::String());
            const auto blob = saveState(*first);
            const auto saved = savedReference(blob, state::ampSlot);
            first.reset();
            expect(original.deleteFile(), "precondition");

            auto restored = makeProcessor(freshRoot()); // a different machine: empty store
            restoreState(*restored, blob);
            const auto status = restored->getSlotStatus(Slot::model);
            expect(status.status == SlotStatus::missing, "should be missing");
            expect(status.origin == ModelOrigin::none);
            expectEquals(status.displayName, juce::String("Gone.nam"));
            expectEquals(status.sha256, saved.sha256);
            expectEquals(status.originalPath, original.getFullPathName());
            expectEquals(status.source, juce::String(state::sources::local));
            expect(restored->getDescription(Slot::model).isEmpty(), "nothing plays in the slot");
            double rms = 0.0;
            expect(render(*restored, rms), "output must be finite");
            expectGreaterThan(rms, 1.0e-3, "the chain must keep playing in DI");

            restoreState(*restored, saveState(*restored));
            expect(savedReference(saveState(*restored), state::ampSlot) == saved, "reference must survive save/load");

            // Reconnect once the file is back.
            expect(a2Model().copyFileTo(original));
            expect(restored->reconnect(Slot::model) == SlotStatus::loaded, "reconnect should load the file");
            expect(restored->getSlotStatus(Slot::model).origin == ModelOrigin::path);
        }

        beginTest("A different file at the saved path: the store's original wins, else it plays flagged as changed");
        {
            const auto root = freshRoot();
            const auto path = copyTo(a2Model(), "Amp.nam");
            auto first = makeProcessor(root);
            expectEquals(first->loadFile(Slot::model, path), juce::String());
            const auto blob = saveState(*first);
            const auto saved = savedReference(blob, state::ampSlot);
            expect(otherModel().copyFileTo(path), "precondition: replace the file at the path");
            expect(ModelStore::hashFile(path) != saved.sha256, "precondition: different bytes");

            auto withStore = makeProcessor(root);
            restoreState(*withStore, blob);
            const auto fromStore = withStore->getSlotStatus(Slot::model);
            expect(fromStore.status == SlotStatus::loaded && fromStore.origin == ModelOrigin::store,
                   "the original's stored copy should play");
            expect(withStore->isModelSlimmable(), "the A2 original (slimmable) plays, not the replacement");

            auto noStore = makeProcessor(freshRoot());
            restoreState(*noStore, blob);
            const auto changed = noStore->getSlotStatus(Slot::model);
            expect(changed.status == SlotStatus::changed, "should be flagged as changed");
            expect(changed.origin == ModelOrigin::path);
            expect(!noStore->isModelSlimmable(), "the replacement file plays");
            const auto resaved = saveState(*noStore);
            expectEquals(savedReference(resaved, state::ampSlot).sha256, saved.sha256,
                         "the original hash must be kept, never silently replaced");
            expect(noStore->getSlotStatus(Slot::model).status == SlotStatus::changed);

            const auto accepted = noStore->relink(Slot::model, path);
            expect(accepted.error.isEmpty() && !accepted.matchedReference, "relinking the changed file is a mismatch");
            expect(noStore->getSlotStatus(Slot::model).status == SlotStatus::loaded);
            expectEquals(noStore->getSlotStatus(Slot::model).sha256, ModelStore::hashFile(path));
        }

        beginTest("A Quality switch after the file was overwritten never keeps claiming the old hash");
        {
            // Another A2 capture with different bytes (the same JSON plus a trailing newline): it switches size too.
            juce::MemoryBlock variant;
            a2Model().loadFileAsData(variant);
            variant.append("\n", 1);
            const auto setLite = [](UmbrielProcessor& processor)
            {
                auto* quality = processor.parameters.getParameter(params::quality);
                quality->setValueNotifyingHost(quality->convertTo0to1(1.0f));
                processor.syncQualityToModel();
            };

            const auto root = freshRoot();
            const auto path = copyTo(a2Model(), "Amp.nam");
            auto processor = makeProcessor(root);
            expectEquals(processor->loadFile(Slot::model, path), juce::String());
            const auto original = processor->getSlotStatus(Slot::model).sha256;
            const auto blobBefore = saveState(*processor);
            expect(path.replaceWithData(variant.getData(), variant.getSize()), "precondition: overwrite the file");
            const auto overwritten = ModelStore::hashFile(path);
            expect(overwritten.isNotEmpty() && overwritten != original, "precondition: different bytes");

            setLite(*processor);
            expectEquals(processor->getAppliedQuality(), 1, "precondition: the switch reloaded the file");
            const auto after = processor->getSlotStatus(Slot::model);
            expectEquals(after.sha256, overwritten, "the slot must describe the bytes that now play, not the old hash");
            const auto blob = saveState(*processor);
            expectEquals(savedReference(blob, state::ampSlot).sha256, overwritten, "the saved hash must be what plays");

            auto reopened = makeProcessor(root);
            restoreState(*reopened, blob);
            const auto status = reopened->getSlotStatus(Slot::model);
            expect(status.status == SlotStatus::loaded && status.origin == ModelOrigin::path,
                   "reopening plays the file that played when it was saved");
            expectEquals(status.sha256, overwritten);

            // A slot flagged "changed" (the session's original hash, another file playing) stays flagged across a
            // switch: what plays didn't change, so neither does the reference.
            auto changed = makeProcessor(freshRoot());
            restoreState(*changed, blobBefore);
            expect(changed->getSlotStatus(Slot::model).status == SlotStatus::changed, "precondition: changed");
            setLite(*changed);
            expectEquals(changed->getAppliedQuality(), 1, "precondition: the switch reloaded the file");
            const auto stillChanged = changed->getSlotStatus(Slot::model);
            expect(stillChanged.status == SlotStatus::changed, "a Quality switch must keep the changed flag");
            expectEquals(stillChanged.sha256, original, "and the session's original hash");
        }
    }

    void relinkTests()
    {
        beginTest("Relink loads the chosen file and reports whether it matches the reference");
        {
            const auto original = copyTo(a2Model(), "Lost.nam");
            auto first = makeProcessor(freshRoot());
            expectEquals(first->loadFile(Slot::model, original), juce::String());
            const auto blob = saveState(*first);
            const auto sha = savedReference(blob, state::ampSlot).sha256;
            expect(original.deleteFile());

            auto processor = makeProcessor(freshRoot());
            restoreState(*processor, blob);
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::missing, "precondition: missing");

            const auto broken = writeBytes("broken.nam", "{ not a model", 13);
            const auto failed = processor->relink(Slot::model, broken);
            expect(failed.error.isNotEmpty() && !failed.matchedReference);
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::missing, "a failed relink changes nothing");
            expectEquals(processor->getSlotStatus(Slot::model).sha256, sha);

            const auto found = copyTo(a2Model(), "Found Elsewhere.nam");
            const auto matched = processor->relink(Slot::model, found);
            expect(matched.error.isEmpty() && matched.matchedReference, "same bytes should match");
            const auto status = processor->getSlotStatus(Slot::model);
            expect(status.status == SlotStatus::loaded);
            expectEquals(status.originalPath, found.getFullPathName(), "the new location becomes the reference");
            expectEquals(status.sha256, sha);

            const auto mismatch = processor->relink(Slot::model, copyTo(otherModel(), "Different.nam"));
            expect(mismatch.error.isEmpty() && !mismatch.matchedReference, "different bytes must not match");
            expect(processor->getSlotStatus(Slot::model).status == SlotStatus::loaded);
        }
    }

    void embeddingTests()
    {
        beginTest("Embedding round-trip: on carries the bytes and restores them; off saves references only");
        {
            const auto original = copyTo(a2Model(), "Embedded Amp.nam");
            const auto ir = copyTo(fixtureIr(), "Embedded Cab.wav");
            auto first = makeProcessor(freshRoot());
            expect(!first->getEmbedModelsInSession(), "embedding is off by default");
            expectEquals(first->loadFile(Slot::model, original), juce::String());
            expectEquals(first->loadFile(Slot::ir, ir), juce::String());
            const auto plain = saveState(*first);
            expectEquals(countEmbedded(plain), 0, "off: no model bytes in the session");
            first->setEmbedModelsInSession(true);
            const auto embedded = saveState(*first);
            expectEquals(countEmbedded(embedded), 2, "on: both user-local files embedded");
            expect(original.deleteFile() && ir.deleteFile(), "precondition: originals gone");

            const auto otherRoot = freshRoot(); // another machine
            auto restored = makeProcessor(otherRoot);
            restoreState(*restored, embedded);
            expect(restored->getEmbedModelsInSession(), "the session's flag is restored");
            const auto amp = restored->getSlotStatus(Slot::model);
            expect(amp.status == SlotStatus::loaded && amp.origin == ModelOrigin::store, "embedded amp should play");
            expect(restored->getSlotStatus(Slot::ir).status == SlotStatus::loaded, "embedded cab should play");
            expect(ModelStore(otherRoot).find(amp.sha256).existsAsFile(), "extracted into the store");
            expectEquals(countEmbedded(saveState(*restored)), 2, "re-saved with the bytes");

            auto withoutBytes = makeProcessor(freshRoot());
            restoreState(*withoutBytes, plain);
            expect(!withoutBytes->getEmbedModelsInSession());
            expect(withoutBytes->getSlotStatus(Slot::model).status == SlotStatus::missing, "off: nothing to restore from");
        }

        beginTest("Embedding cap: slots beyond the budget stay references, and oversized data is not read");
        {
            expectEquals((juce::int64) state::maxEmbeddedBytes, ModelStore::maxFileBytes,
                         "any file the loader accepts must fit");
            juce::MemoryBlock amp, cab;
            a2Model().loadFileAsData(amp);
            fixtureIr().loadFileAsData(cab);
            std::array<state::SlotReference, state::numSlots> slots;
            slots[state::ampSlot] = { { a2Model().getFullPathName(), ModelStore::hashBytes(amp), "A2.nam" }, SlotStatus::loaded };
            slots[state::cabSlot] = { { fixtureIr().getFullPathName(), ModelStore::hashBytes(cab), "cab.wav" }, SlotStatus::loaded };
            state::EmbeddedModels embedding;
            embedding.enabled = true;
            embedding.bytes = { amp, cab };

            embedding.capBytes = amp.getSize() + cab.getSize() - 1;
            auto chosen = state::slotsToEmbed(slots, embedding);
            expect(chosen[state::ampSlot] && !chosen[state::cabSlot], "the cab no longer fits after the amp");
            const auto capped = state::writeSession(state::defaultParamValues(), slots, embedding);
            expect(capped.getChildWithProperty("name", "cab").getChildWithName("Embedded").isValid() == false);
            expect(capped.getChildWithProperty("name", "amp").getChildWithName("Embedded").isValid());

            embedding.capBytes = state::maxEmbeddedBytes;
            const auto full = state::writeSession(state::defaultParamValues(), slots, embedding);
            expect(!state::readSession(full, amp.getSize() - 1).embedded[state::ampSlot].getSize(),
                   "data over the read budget must be dropped");
            const auto read = state::readSession(full);
            expect(read.embedded[state::ampSlot] == amp && read.embedded[state::cabSlot] == cab, "both read back");

            // Bytes that don't hash to the reference are never embedded.
            embedding.bytes = { cab, amp };
            chosen = state::slotsToEmbed(slots, embedding);
            expect(!chosen[state::ampSlot] && !chosen[state::cabSlot], "mismatched bytes must not be embedded");

            // Nor is a TONE3000 model, with matching bytes and room to spare.
            embedding.bytes = { amp, cab };
            slots[state::ampSlot].reference.source = state::sources::tone3000;
            chosen = state::slotsToEmbed(slots, embedding);
            expect(!chosen[state::ampSlot] && chosen[state::cabSlot], "a TONE3000 model must never be embedded");
        }

        beginTest("A TONE3000 model is never embedded, whatever the session or path says");
        {
            // In the store, TONE3000 wins over local in either order.
            {
                ModelStore order(freshRoot());
                const auto file = copyTo(otherModel(), "Order.nam");
                expectEquals(order.importFile(file).source, juce::String(state::sources::local));
                expectEquals(order.importFile(file, state::sources::tone3000).source, juce::String(state::sources::tone3000),
                             "a later TONE3000 import must mark a local entry as TONE3000");
                expectEquals(order.importFile(file).source, juce::String(state::sources::tone3000), "and it stays so");
            }

            const auto root = freshRoot();
            const auto downloaded = copyTo(a2Model(), "From TONE3000.nam");
            ModelStore(root).importFile(downloaded, state::sources::tone3000);

            auto processor = makeProcessor(root);
            processor->setEmbedModelsInSession(true);
            expectEquals(processor->loadFile(Slot::model, downloaded), juce::String()); // loaded as a local file
            expectEquals(processor->getSlotStatus(Slot::model).source, juce::String(state::sources::tone3000),
                         "the store's TONE3000 source is sticky");
            const auto blob = saveState(*processor);
            expectEquals(countEmbedded(blob), 0, "a TONE3000 model must not be embedded");

            // A crafted session that marks it local and carries its bytes: nothing reaches the store.
            auto local = makeProcessor(freshRoot());
            local->setEmbedModelsInSession(true);
            const auto ownCopy = copyTo(a2Model(), "Own.nam");
            expectEquals(local->loadFile(Slot::model, ownCopy), juce::String());
            const auto localBlob = saveState(*local);
            expectEquals(countEmbedded(localBlob), 1, "precondition: a local file is embedded");
            auto xml = xmlOf(localBlob);
            for (auto* slot : xml->getChildWithTagNameIterator("Slot"))
                if (slot->getStringAttribute("name") == "amp")
                    slot->setAttribute("source", state::sources::tone3000);
            expect(ownCopy.deleteFile());
            const auto emptyRoot = freshRoot();
            auto restored = makeProcessor(emptyRoot);
            restoreState(*restored, blobFromXml(*xml));
            expect(restored->getSlotStatus(Slot::model).status == SlotStatus::missing, "TONE3000 bytes must be ignored");
            expect(listing(emptyRoot).empty(), "nothing extracted");

            // Relinking a TONE3000 reference to the same bytes keeps it TONE3000.
            const auto relinked = restored->relink(Slot::model, copyTo(a2Model(), "Found.nam"));
            expect(relinked.matchedReference, "precondition: same bytes");
            expectEquals(restored->getSlotStatus(Slot::model).source, juce::String(state::sources::tone3000));
            restored->setEmbedModelsInSession(true);
            expectEquals(countEmbedded(saveState(*restored)), 0, "still never embedded after a relink");
        }

        beginTest("A session saved while a TONE3000 model is being copied into the store doesn't embed it");
        {
            const auto root = freshRoot();
            auto processor = makeProcessor(root);
            processor->setEmbedModelsInSession(true);
            const auto downloaded = copyTo(a2Model(), "New Download.nam");
            int saves = 0, embeddedDuringImport = -1;
            juce::String sourceDuringImport, shaDuringImport;
            // The host's state thread, reproduced at the point the store is copying the file.
            processor->getModelStore().setImportHookForTesting([&]
            {
                const auto blob = saveState(*processor);
                ++saves;
                embeddedDuringImport = countEmbedded(blob);
                sourceDuringImport = savedReference(blob, state::ampSlot).source;
                shaDuringImport = savedReference(blob, state::ampSlot).sha256;
            });
            expectEquals(processor->loadFile(Slot::model, downloaded, state::sources::tone3000), juce::String());
            processor->getModelStore().setImportHookForTesting({});

            expectEquals(saves, 1, "precondition: a save happened during the import");
            expectEquals(shaDuringImport, ModelStore::hashFile(a2Model()), "precondition: the new model was installed");
            expectEquals(sourceDuringImport, juce::String(state::sources::tone3000),
                         "the reference must be in place, with its source, as soon as the model plays");
            expectEquals(embeddedDuringImport, 0, "a TONE3000 model must not be embedded mid-import");
            expectEquals(countEmbedded(saveState(*processor)), 0);
        }

        beginTest("A hash the store records as TONE3000 is never embedded, even under a local reference");
        {
            const auto root = freshRoot();
            const auto file = copyTo(a2Model(), "Shared.nam");
            auto processor = makeProcessor(root);
            processor->setEmbedModelsInSession(true);
            expectEquals(processor->loadFile(Slot::model, file), juce::String());
            expectEquals(processor->getSlotStatus(Slot::model).source, juce::String(state::sources::local));
            expectEquals(countEmbedded(saveState(*processor)), 1, "precondition: a local file is embedded");

            // Another plugin instance sharing the store learns it came from TONE3000.
            ModelStore(root).importFile(file, state::sources::tone3000);
            expectEquals(countEmbedded(saveState(*processor)), 0, "the store's TONE3000 record must win");
        }
    }

    void fixtureTests()
    {
        beginTest("Old fixtures still load; a v1 session finds its moved files in the store");
        {
            juce::MemoryBlock schema0, schema1;
            stateFixtures.getChildFile("session-schema0.bin").loadFileAsData(schema0);
            stateFixtures.getChildFile("session-schema1.bin").loadFileAsData(schema1);
            expect(schema0.getSize() > 8 && schema1.getSize() > 8, "fixtures missing");

            auto old = makeProcessor(freshRoot());
            restoreState(*old, schema0);
            expect(old->getSlotStatus(Slot::model).status == SlotStatus::missing, "schema 0: missing (no hash to look up)");
            expectWithinAbsoluteError(old->parameters.getRawParameterValue(params::input)->load(), 6.0f, 1.0e-4f);

            const auto root = freshRoot();
            auto v1 = makeProcessor(root);
            restoreState(*v1, schema1);
            const auto amp = v1->getSlotStatus(Slot::model);
            expect(amp.status == SlotStatus::missing, "v1 fixture paths never exist");
            expectEquals(ModelStore::hashFile(a2AsRecorded()), a2RecordedSha, "precondition: the recorded A2.nam bytes");
            expectEquals(amp.sha256, a2RecordedSha, "v1 fixture references A2.nam by hash");
            expectEquals(amp.displayName, juce::String("A2.nam"));
            expectWithinAbsoluteError(v1->parameters.getRawParameterValue(params::input)->load(), 6.0f, 1.0e-4f);
            expectWithinAbsoluteError(v1->parameters.getRawParameterValue(params::compOn)->load(), 1.0f, 1.0e-4f);
            expectWithinAbsoluteError(v1->parameters.getRawParameterValue(params::eqBass)->load(), 3.0f, 1.0e-4f);

            ModelStore store(root);
            expect(store.importFile(a2AsRecorded()).ok() && store.importFile(fixtureIr()).ok());
            auto again = makeProcessor(root);
            restoreState(*again, schema1);
            expect(again->getSlotStatus(Slot::model).status == SlotStatus::loaded, "amp from the store");
            expect(again->getSlotStatus(Slot::ir).status == SlotStatus::loaded, "cab from the store");
            expect(again->getSlotStatus(Slot::model).originalPath.startsWith("U:\\UmbrielFixtures"), "path kept");
            double rms = 0.0;
            expect(render(*again, rms) && rms > 1.0e-3);
        }
    }

    void isolationTests()
    {
        beginTest("The test run never touches the real app-data store, and processors write only inside their root");
        {
            expectEquals(ModelStore::defaultRoot().getFullPathName(), testRunModelStore.dir.getFullPathName(), "the suite must redirect the default store");
            expect(ModelStore::defaultRoot() != ModelStore::platformRoot());
            expect(ModelStore::platformRoot().getFullPathName().endsWith(
                       juce::File::addTrailingSeparator("Umbriel Audio") + juce::File::addTrailingSeparator("Umbriel Bass") + "models"),
                   ModelStore::platformRoot().getFullPathName());
            {
                UmbrielProcessor fresh;
                expectEquals(fresh.getModelStore().getRoot().getFullPathName(), testRunModelStore.dir.getFullPathName(), "processors use the redirected default");
            }

            const auto before = listing(testRunModelStore.dir);
            const auto root = freshRoot();
            const auto amp = copyTo(a2Model(), "Isolated.nam");
            {
                auto processor = makeProcessor(root);
                processor->setEmbedModelsInSession(true);
                expectEquals(processor->loadFile(Slot::model, amp), juce::String());
                expectEquals(processor->loadFile(Slot::ir, fixtureIr()), juce::String());
                const auto blob = saveState(*processor);
                expect(amp.deleteFile());
                auto restored = makeProcessor(root);
                restoreState(*restored, blob);
                restored->relink(Slot::model, a2Model());
                saveState(*restored);
            }
            expect(listing(testRunModelStore.dir) == before, "the default store changed");
            const auto entries = listing(root);
            expectEquals((int) entries.size(), 3, "two entries and the index");
            for (const auto& [name, size] : entries)
            {
                const bool entry = name.length() == 68 && ModelStore::isValidSha256(name.substring(0, 64))
                                   && ModelStore::normalisedExtension(name).isNotEmpty();
                expect(entry || name == "index.json", "unexpected file in the store: " + name);
            }
        }
    }
};

static ModelStoreTests modelStoreTests;
