// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

// Bass profiles (Source/state/BassProfile.*): round-trip with the snippet, list/select/rename/delete, the uncalibrated
// fallback, corrupt-file tolerance, atomic writes under a simulated failure, and profiles staying out of rigs.

#include <cmath>
#include <vector>

#include <juce_core/juce_core.h>

#include "state/BassProfile.h"
#include "state/ParamIds.h"
#include "state/Rig.h"

namespace
{
using namespace umbriel;
using namespace umbriel::state;
using dsp::comp::Character;

constexpr double fs = 48000.0;

// A scratch profiles folder, deleted afterwards.
struct ScratchDir
{
    juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("umbriel-profiles-test-" + juce::Uuid().toString());
    ScratchDir() { dir.createDirectory(); }
    ~ScratchDir() { dir.deleteRecursively(); }
};

std::vector<float> testNote()
{
    std::vector<float> v((size_t) (1.5 * fs));
    for (size_t i = 0; i < v.size(); ++i)
    {
        const double t = (double) i / fs;
        const double env = std::min(1.0, t / 0.05) * std::exp(-t * 0.8);
        v[i] = (float) (env * (0.1 * std::sin(2.0 * dsp::pi * 55.0 * t) + 0.04 * std::sin(2.0 * dsp::pi * 110.0 * t)));
    }
    return v;
}

// The profile's JSON with an edit applied to the parsed document.
template <typename Fn>
juce::String edited(const BassProfile& p, Fn&& edit)
{
    auto doc = juce::JSON::parse(p.toJson());
    edit(doc);
    return juce::JSON::toString(doc);
}

int countTempFiles(const juce::File& dir)
{
    return dir.findChildFiles(juce::File::findFiles, false, "*.tmp-*").size();
}
} // namespace

class BassProfileTests : public juce::UnitTest
{
public:
    BassProfileTests() : juce::UnitTest("Bass profiles", "BassProfiles") {}

    void runTest() override
    {
        roundTrip();
        management();
        corruptFiles();
        atomicWrite();
        neverInRigs();
    }

private:
    void roundTrip()
    {
        beginTest("A calibrated profile and its snippet round-trip; LN-low recomputes from the stored snippet");
        ScratchDir scratch;
        const auto note = testNote();
        const auto result = analysis::CalibrationAnalyser::analyse(note, {}, {});
        expect(result.isUsable(), "precondition: " + result.statusText());

        BassProfileStore store(scratch.dir);
        auto profile = store.create("Alembic", Pickups::active);
        expect(profile.id.isNotEmpty(), "created");
        expect(profile.needsCalibrateHint(), "a new profile is uncalibrated");
        expect(profile.applyCalibration(result), "calibration applied");
        expect(!profile.needsCalibrateHint(), "calibrated: no hint");
        expect(store.saveSnippet(profile, note, fs).wasOk(), "snippet saved");
        expect(store.save(profile).wasOk(), "profile saved");

        BassProfileStore again(scratch.dir);
        const auto all = again.list();
        expectEquals(all.size(), 1, "one profile");
        if (all.size() != 1)
            return;
        const auto& back = all.getReference(0);
        expectEquals(back.id, profile.id);
        expectEquals(back.name, juce::String("Alembic"));
        expect(back.pickups == Pickups::active, "pickups");
        expect(back.calibrated, "calibrated");
        expectEquals(back.gainDb, result.gainDb, "gain");
        expectEquals(back.peakDb, result.peakDb, "peak");
        for (size_t i = 0; i < 3; ++i)
        {
            expectEquals(back.loudestNoteDb[i], result.loudestNoteDb[i], "LN " + juce::String((int) i));
            expectEquals(back.typicalDb[i], result.typicalDb[i], "typical " + juce::String((int) i));
        }
        expectEquals(back.loudestNoteLowDb, result.loudestNoteLowDb, "LN-low");
        expectEquals(back.lowPassHz, result.lowPassHz, "low-pass corner");
        expect(!back.typicalMeasured, "typical not measured (take skipped)");
        expectEquals(back.snippet, profile.id + ".wav", "snippet reference");
        expectEquals(back.date, profile.date, "date");
        expectEquals(back.toJson(), profile.toJson(), "re-save is stable");
        for (const auto c : analysis::calibrationStyles)
            expectEquals(back.calibratedLoudestNoteDb(c), result.calibratedLoudestNoteDb(c), "calibrated LN");

        std::vector<float> snippet;
        double rate = 0.0;
        expect(again.loadSnippet(back, snippet, rate), "snippet loads");
        expectEquals(rate, fs, "snippet rate");
        expect(snippet == note, "snippet is bit-exact");
        auto recomputed = result;
        analysis::CalibrationAnalyser::recomputeLow(recomputed, snippet, back.lowPassHz, rate);
        expectEquals(recomputed.loudestNoteLowDb, back.loudestNoteLowDb, "LN-low from the stored snippet");
    }

    void management()
    {
        beginTest("List, select, rename and delete; no selection falls back to uncalibrated LN = -12 dBFS");
        ScratchDir scratch;
        BassProfileStore store(scratch.dir);
        const auto fallback = store.getSelected();
        expect(fallback.needsCalibrateHint(), "nothing selected: Calibrate hint");
        for (const auto c : analysis::calibrationStyles)
            expectEquals(fallback.calibratedLoudestNoteDb(c), -12.0, "fallback LN");
        expectEquals(fallback.calibratedLoudestNoteLowDb(), -12.0, "fallback LN-low");
        expectEquals(fallback.calibratedTypicalDb(Character::smooth), -18.0, "fallback typical");

        const auto squier = store.create("Squier P", Pickups::passive);
        const auto alembic = store.create("  Alembic\n", Pickups::active);
        expectEquals(alembic.name, juce::String("Alembic"), "names are trimmed and printable");
        auto all = store.list();
        expectEquals(all.size(), 2);
        if (all.size() == 2)
        {
            expectEquals(all[0].name, juce::String("Alembic"), "sorted by name");
            expectEquals(all[1].name, juce::String("Squier P"));
        }

        expect(store.select(squier.id).wasOk(), "select");
        expectEquals(store.getSelectedId(), squier.id);
        expectEquals(store.getSelected().name, juce::String("Squier P"));
        expect(store.select("00000000-0000-0000-0000-000000000000").failed(), "selecting an unknown id fails");
        expectEquals(store.getSelectedId(), squier.id, "selection unchanged");

        expect(store.rename(squier.id, "Squier P '78").wasOk(), "rename");
        expectEquals(store.getSelected().name, juce::String("Squier P '78"), "selected profile renamed");
        expect(store.rename(squier.id, "   ").failed(), "empty name rejected");
        expect(store.rename("nope", "x").failed(), "unknown id rejected");
        expectEquals(store.create(juce::String::repeatedString("x", 200), Pickups::passive).name.length(),
                     BassProfile::maxNameLength, "long names are cut");

        auto withSnippet = squier;
        expect(store.load(squier.id, withSnippet), "load");
        expect(store.saveSnippet(withSnippet, testNote(), fs).wasOk() && store.save(withSnippet).wasOk(), "snippet");
        const auto snippetFile = scratch.dir.getChildFile(withSnippet.snippet);
        expect(snippetFile.existsAsFile(), "precondition: snippet on disk");
        expect(store.remove(squier.id).wasOk(), "delete");
        expect(!snippetFile.exists(), "snippet deleted with the profile");
        expect(store.getSelectedId().isEmpty(), "deleting the selected profile clears the selection");
        expect(store.getSelected().needsCalibrateHint(), "falls back to uncalibrated");
        expectEquals(store.list().size(), 2, "the others remain");
        expect(store.remove(squier.id).failed(), "deleting twice fails");

        const auto defaultDir = BassProfileStore::defaultDirectory();
        expect(defaultDir.isAChildOf(juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)),
               "profiles live in the user app-data folder");
        expect(defaultDir.getFullPathName().replaceCharacter('\\', '/').endsWith("Umbriel Audio/Umbriel Bass/profiles"),
               "profiles folder: " + defaultDir.getFullPathName());
    }

    void corruptFiles()
    {
        beginTest("Corrupt, foreign, newer and mismatched files are skipped, never deleted");
        ScratchDir scratch;
        BassProfileStore store(scratch.dir);
        const auto good = store.create("Jazz", Pickups::passive);

        BassProfile copy = good;
        copy.id = "11111111-2222-3333-4444-555555555555";
        const auto fileFor = [&](const juce::String& stem) { return scratch.dir.getChildFile(stem + ".json"); };
        fileFor("aaaaaaaa-0000-0000-0000-000000000001").replaceWithText("\x01\x02 not json {{{");
        fileFor("aaaaaaaa-0000-0000-0000-000000000002").replaceWithText(good.toJson().dropLastCharacters(20));
        fileFor("aaaaaaaa-0000-0000-0000-000000000003").replaceWithText("{\"format\":\"umbriel-bass-rig\",\"version\":1}");
        fileFor("aaaaaaaa-0000-0000-0000-000000000004").replaceWithText(edited(good, [](juce::var& doc) {
            doc.getDynamicObject()->setProperty("schemaVersion", 99);
        }));
        fileFor("aaaaaaaa-0000-0000-0000-000000000005").replaceWithText(copy.toJson()); // id doesn't match the file
        fileFor("aaaaaaaa-0000-0000-0000-000000000006").replaceWithText("");

        const auto all = store.list();
        expectEquals(all.size(), 1, "only the good profile is listed");
        expectEquals(store.getSkippedFiles().size(), 6, "skipped: " + store.getSkippedFiles().joinIntoString(", "));
        expectEquals(scratch.dir.findChildFiles(juce::File::findFiles, false, "*.json").size(), 7, "nothing deleted");

        // Newer schema really is the reason it was skipped (the replace above hit).
        BassProfile probe;
        expect(probe.parse(fileFor("aaaaaaaa-0000-0000-0000-000000000004").loadFileAsString()).failed(),
               "newer schema rejected");
        expect(probe.parse(good.toJson()).wasOk(), "precondition: the good one parses");

        // A selection pointing at a corrupt file falls back.
        scratch.dir.getChildFile("selected-profile.txt").replaceWithText("aaaaaaaa-0000-0000-0000-000000000001");
        expect(store.getSelected().needsCalibrateHint(), "corrupt selection: uncalibrated fallback");
        scratch.dir.getChildFile("selected-profile.txt").replaceWithText("../../etc/passwd");
        expect(store.getSelectedId().isEmpty(), "a path in the selection file is ignored");

        // Out-of-range and non-finite numbers are clamped or defaulted.
        const auto weird = edited(good, [](juce::var& doc) {
            auto* cal = doc.getProperty("calibration", {}).getDynamicObject();
            cal->setProperty("gainDb", 1.0e300);
            cal->setProperty("peakDb", "loud");
            cal->getProperty("loudestNoteDb").getDynamicObject()->setProperty("punch", -1.0e9);
        });
        BassProfile w;
        expect(w.parse(weird).wasOk(), "parses");
        expectEquals(w.gainDb, analysis::CalibrationAnalyser::maxGainDb, "gain clamped");
        expectEquals(w.peakDb, BassProfile {}.peakDb, "non-number defaulted");
        expectEquals(w.loudestNoteDb[1], -200.0, "level clamped");
    }

    void atomicWrite()
    {
        beginTest("Atomic write: a failure before the rename leaves the old file intact and no temp file");
        ScratchDir scratch;
        BassProfileStore store(scratch.dir);
        const auto p = store.create("Precision", Pickups::passive);
        const auto file = scratch.dir.getChildFile(p.id + ".json");
        const auto before = file.loadFileAsString();

        int calls = 0;
        store.beforeCommitForTesting = [&](const juce::File& temp) {
            ++calls;
            // The new contents are complete in the temp file; the target still has the old ones.
            expect(temp.loadFileAsString().contains("Renamed"), "temp holds the new profile");
            expect(file.loadFileAsString() == before, "target untouched before the rename");
            return false;
        };
        expect(store.rename(p.id, "Renamed").failed(), "simulated failure is reported");
        expectEquals(calls, 1, "precondition: the failure point was reached");
        expectEquals(file.loadFileAsString(), before, "old file unchanged");
        expectEquals(countTempFiles(scratch.dir), 0, "temp file cleaned up");
        BassProfile back;
        expect(store.load(p.id, back) && back.name == "Precision", "old profile still loads");

        store.beforeCommitForTesting = nullptr;
        expect(store.rename(p.id, "Renamed").wasOk(), "then a normal write works");
        expect(store.load(p.id, back) && back.name == "Renamed", "new name stored");
        expectEquals(countTempFiles(scratch.dir), 0, "no temp left after success");
    }

    void neverInRigs()
    {
        beginTest("Profiles are never written into rig JSON and no parameter carries calibration");
        ScratchDir scratch;
        BassProfileStore store(scratch.dir);
        auto p = store.create("Alembic", Pickups::active);
        expect(p.applyCalibration(analysis::CalibrationAnalyser::analyse(testNote(), {}, {})), "calibrated");
        expect(store.save(p).wasOk() && store.select(p.id).wasOk(), "saved and selected");

        Rig rig;
        const auto json = rig.toJson();
        for (const char* key : { "calibration", "loudestNote", "gainDb", "typicalDb", "profile", "snippet", "pickups" })
            expect(!json.containsIgnoreCase(key), juce::String("rig JSON has no '") + key + "'");
        for (const auto& spec : params::registry)
        {
            const juce::String id(spec.id);
            for (const char* word : { "calib", "profile", "loudest" })
                expect(!id.containsIgnoreCase(word), "parameter '" + id + "' isn't calibration");
        }

        // A profile JSON is not a rig, and a rig is not a profile.
        Rig asRig;
        expect(asRig.parse(p.toJson()).failed(), "a profile doesn't parse as a rig");
        BassProfile asProfile;
        expect(asProfile.parse(json).failed(), "a rig doesn't parse as a profile");
        expect(!scratch.dir.getChildFile(p.id + ".json").loadFileAsString().contains(Rig::formatName),
               "profile file isn't a rig");
    }
};

static BassProfileTests bassProfileTests;
