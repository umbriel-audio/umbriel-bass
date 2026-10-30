// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "BassProfile.h"

#include <algorithm>

#include <juce_audio_formats/juce_audio_formats.h>

namespace umbriel::state
{
namespace
{
const juce::Identifier formatId { "format" };
const juce::Identifier schemaVersionId { "schemaVersion" };
const juce::Identifier idId { "id" };
const juce::Identifier nameId { "name" };
const juce::Identifier pickupsId { "pickups" };
const juce::Identifier calibrationId { "calibration" };
const juce::Identifier calibratedId { "calibrated" };
const juce::Identifier gainDbId { "gainDb" };
const juce::Identifier peakDbId { "peakDb" };
const juce::Identifier loudestNoteDbId { "loudestNoteDb" };
const juce::Identifier loudestNoteLowDbId { "loudestNoteLowDb" };
const juce::Identifier lowPassHzId { "lowPassHz" };
const juce::Identifier typicalDbId { "typicalDb" };
const juce::Identifier typicalMeasuredId { "typicalMeasured" };
const juce::Identifier snippetId { "snippet" };
const juce::Identifier dateId { "date" };
const juce::Identifier styleIds[] = { "smooth", "punch", "clean" }; // the order of analysis::calibrationStyles

constexpr const char* selectionFileName = "selected-profile.txt";
constexpr double minLevelDb = -200.0, maxLevelDb = 24.0;

bool isNumber(const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

double readNumber(const juce::var& v, double fallback, double lo, double hi)
{
    if (!isNumber(v))
        return fallback;
    const double d = (double) v;
    return std::isfinite(d) ? juce::jlimit(lo, hi, d) : fallback;
}

juce::var styleObject(const std::array<double, 3>& values)
{
    auto* o = new juce::DynamicObject();
    for (size_t i = 0; i < values.size(); ++i)
        o->setProperty(styleIds[i], values[i]);
    return o;
}

void readStyles(const juce::var& v, std::array<double, 3>& values)
{
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = readNumber(v.getProperty(styleIds[i], {}), values[i], minLevelDb, maxLevelDb);
}
} // namespace

BassProfile BassProfile::uncalibrated()
{
    BassProfile p;
    p.name = "Uncalibrated";
    return p;
}

bool BassProfile::applyCalibration(const analysis::CalibrationResult& result)
{
    if (!result.isUsable())
        return false;
    calibrated = true;
    gainDb = result.gainDb;
    peakDb = result.peakDb;
    loudestNoteDb = result.loudestNoteDb;
    loudestNoteLowDb = result.loudestNoteLowDb;
    lowPassHz = result.lowPassHz;
    typicalDb = result.typicalDb;
    typicalMeasured = result.takeStatus == analysis::TakeStatus::ok;
    date = juce::Time::getCurrentTime().toISO8601(true);
    return true;
}

juce::String BassProfile::toJson() const
{
    auto* cal = new juce::DynamicObject();
    cal->setProperty(calibratedId, calibrated);
    cal->setProperty(gainDbId, gainDb);
    cal->setProperty(peakDbId, peakDb);
    cal->setProperty(loudestNoteDbId, styleObject(loudestNoteDb));
    cal->setProperty(loudestNoteLowDbId, loudestNoteLowDb);
    cal->setProperty(lowPassHzId, lowPassHz);
    cal->setProperty(typicalDbId, styleObject(typicalDb));
    cal->setProperty(typicalMeasuredId, typicalMeasured);
    cal->setProperty(snippetId, snippet);
    cal->setProperty(dateId, date);

    auto* root = new juce::DynamicObject();
    root->setProperty(formatId, formatName);
    root->setProperty(schemaVersionId, schemaVersion);
    root->setProperty(idId, id);
    root->setProperty(nameId, name);
    root->setProperty(pickupsId, pickups == Pickups::active ? "active" : "passive");
    root->setProperty(calibrationId, juce::var(cal));
    return juce::JSON::toString(juce::var(root));
}

juce::Result BassProfile::parse(const juce::String& json)
{
    juce::var doc;
    if (const auto r = juce::JSON::parse(json, doc); r.failed())
        return juce::Result::fail("Not JSON: " + r.getErrorMessage());
    if (!doc.isObject() || doc.getProperty(formatId, {}).toString() != formatName)
        return juce::Result::fail("Not a bass profile");
    const auto version = doc.getProperty(schemaVersionId, {});
    if (!isNumber(version) || (int) version < 1)
        return juce::Result::fail("Missing schema version");
    if ((int) version > schemaVersion)
        return juce::Result::fail("Made by a newer version (schema " + version.toString() + ")");

    BassProfile p;
    p.id = doc.getProperty(idId, {}).toString();
    p.name = BassProfileStore::sanitiseName(doc.getProperty(nameId, {}).toString());
    if (p.id.isEmpty())
        return juce::Result::fail("Missing id");
    if (p.name.isEmpty())
        p.name = "Bass";
    p.pickups = doc.getProperty(pickupsId, {}).toString() == "active" ? Pickups::active : Pickups::passive;

    const auto cal = doc.getProperty(calibrationId, {});
    if (cal.isObject())
    {
        p.calibrated = (bool) cal.getProperty(calibratedId, false);
        p.gainDb = readNumber(cal.getProperty(gainDbId, {}), 0.0, -analysis::CalibrationAnalyser::maxGainDb,
                              analysis::CalibrationAnalyser::maxGainDb);
        p.peakDb = readNumber(cal.getProperty(peakDbId, {}), p.peakDb, minLevelDb, maxLevelDb);
        readStyles(cal.getProperty(loudestNoteDbId, {}), p.loudestNoteDb);
        p.loudestNoteLowDb = readNumber(cal.getProperty(loudestNoteLowDbId, {}), p.loudestNoteLowDb, minLevelDb,
                                        maxLevelDb);
        p.lowPassHz = readNumber(cal.getProperty(lowPassHzId, {}), p.lowPassHz, dsp::LinkwitzRileyCrossover::minSplitHz,
                                 dsp::LinkwitzRileyCrossover::maxSplitHz);
        readStyles(cal.getProperty(typicalDbId, {}), p.typicalDb);
        p.typicalMeasured = (bool) cal.getProperty(typicalMeasuredId, false);
        p.snippet = juce::File::createLegalFileName(cal.getProperty(snippetId, {}).toString());
        p.date = cal.getProperty(dateId, {}).toString();
    }
    *this = p;
    return juce::Result::ok();
}

// ---- Store --------------------------------------------------------------------

juce::File BassProfileStore::defaultDirectory()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel Bass")
        .getChildFile("profiles");
}

juce::File BassProfileStore::activeDirectory()
{
    const auto overridePath = juce::SystemStats::getEnvironmentVariable("UMBRIEL_BASS_PROFILES", {});
    if (overridePath.isNotEmpty() && juce::File::isAbsolutePath(overridePath))
        return juce::File(overridePath);
    return defaultDirectory();
}

BassProfileStore::BassProfileStore(juce::File dir) : directory(std::move(dir)) {}

juce::String BassProfileStore::sanitiseName(const juce::String& name)
{
    juce::String s;
    for (auto c : name)
        s << (juce::CharacterFunctions::isPrintable(c) ? juce::String::charToString(c) : juce::String(" "));
    return s.trim().substring(0, BassProfile::maxNameLength).trim();
}

bool BassProfileStore::isValidId(const juce::String& id)
{
    return id.isNotEmpty() && id.length() <= 64 && id.containsOnly("0123456789abcdefABCDEF-");
}

juce::Array<BassProfile> BassProfileStore::list()
{
    skipped.clear();
    juce::Array<BassProfile> result;
    for (const auto& f : directory.findChildFiles(juce::File::findFiles, false, "*.json"))
    {
        BassProfile p;
        // The id must match the file name, so a copied file can't shadow another profile.
        if (f.getSize() > 1024 * 1024 || p.parse(f.loadFileAsString()).failed() || p.id != f.getFileNameWithoutExtension())
        {
            skipped.add(f.getFileName());
            continue;
        }
        result.add(p);
    }
    std::sort(result.begin(), result.end(), [](const BassProfile& a, const BassProfile& b) {
        return a.name.compareNatural(b.name) < 0;
    });
    return result;
}

BassProfile BassProfileStore::create(const juce::String& name, Pickups pickups)
{
    BassProfile p;
    p.id = juce::Uuid().toDashedString();
    p.name = sanitiseName(name);
    if (p.name.isEmpty())
        p.name = "Bass";
    p.pickups = pickups;
    if (save(p).failed())
        p.id = {};
    return p;
}

juce::Result BassProfileStore::save(const BassProfile& profile)
{
    if (!isValidId(profile.id))
        return juce::Result::fail("Invalid profile id");
    const auto json = profile.toJson();
    return writeAtomically(fileFor(profile.id), juce::MemoryBlock(json.toRawUTF8(), json.getNumBytesAsUTF8()));
}

bool BassProfileStore::load(const juce::String& id, BassProfile& out) const
{
    if (!isValidId(id))
        return false;
    const auto f = fileFor(id);
    BassProfile p;
    if (!f.existsAsFile() || f.getSize() > 1024 * 1024 || p.parse(f.loadFileAsString()).failed() || p.id != id)
        return false;
    out = p;
    return true;
}

juce::Result BassProfileStore::rename(const juce::String& id, const juce::String& newName)
{
    const auto name = sanitiseName(newName);
    if (name.isEmpty())
        return juce::Result::fail("A profile needs a name");
    BassProfile p;
    if (!load(id, p))
        return juce::Result::fail("No such profile");
    p.name = name;
    return save(p);
}

juce::Result BassProfileStore::remove(const juce::String& id)
{
    BassProfile p;
    if (!load(id, p))
        return juce::Result::fail("No such profile");
    if (p.snippet.isNotEmpty())
        directory.getChildFile(p.snippet).deleteFile();
    if (!fileFor(id).deleteFile())
        return juce::Result::fail("Couldn't delete " + fileFor(id).getFullPathName());
    if (getSelectedId() == id)
        directory.getChildFile(selectionFileName).deleteFile();
    return juce::Result::ok();
}

juce::Result BassProfileStore::select(const juce::String& id)
{
    BassProfile p;
    if (!load(id, p))
        return juce::Result::fail("No such profile");
    return writeAtomically(directory.getChildFile(selectionFileName),
                           juce::MemoryBlock(id.toRawUTF8(), id.getNumBytesAsUTF8()));
}

juce::Result BassProfileStore::clearSelection()
{
    const auto f = getSelectionFile();
    if (f.exists() && !f.deleteFile())
        return juce::Result::fail("Couldn't delete " + f.getFullPathName());
    return juce::Result::ok();
}

juce::File BassProfileStore::getSelectionFile() const
{
    return directory.getChildFile(selectionFileName);
}

juce::String BassProfileStore::getSelectedId() const
{
    const auto f = directory.getChildFile(selectionFileName);
    if (!f.existsAsFile() || f.getSize() > 256)
        return {};
    const auto id = f.loadFileAsString().trim();
    return isValidId(id) ? id : juce::String();
}

BassProfile BassProfileStore::getSelected() const
{
    BassProfile p;
    if (load(getSelectedId(), p))
        return p;
    return BassProfile::uncalibrated();
}

juce::Result BassProfileStore::saveSnippet(BassProfile& profile, const std::vector<float>& samples, double sampleRate)
{
    if (!isValidId(profile.id))
        return juce::Result::fail("Invalid profile id");
    juce::MemoryBlock data;
    {
        auto stream = std::make_unique<juce::MemoryOutputStream>(data, false);
        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions {}
                                 .withSampleRate(sampleRate)
                                 .withNumChannels(1)
                                 .withBitsPerSample(32)
                                 .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
        std::unique_ptr<juce::OutputStream> out = std::move(stream);
        auto writer = wav.createWriterFor(out, options);
        if (writer == nullptr)
            return juce::Result::fail("Couldn't encode the snippet");
        const float* channels[] = { samples.data() };
        if (!writer->writeFromFloatArrays(channels, 1, (int) samples.size()))
            return juce::Result::fail("Couldn't encode the snippet");
    }
    const auto name = profile.id + ".wav";
    if (const auto r = writeAtomically(directory.getChildFile(name), data); r.failed())
        return r;
    profile.snippet = name;
    return juce::Result::ok();
}

bool BassProfileStore::loadSnippet(const BassProfile& profile, std::vector<float>& samples, double& sampleRate) const
{
    if (profile.snippet.isEmpty())
        return false;
    juce::WavAudioFormat wav;
    auto stream = directory.getChildFile(profile.snippet).createInputStream();
    if (stream == nullptr)
        return false;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.release(), true));
    if (reader == nullptr || reader->numChannels < 1 || reader->lengthInSamples <= 0
        || reader->lengthInSamples > (juce::int64) (60.0 * reader->sampleRate))
        return false;
    juce::AudioBuffer<float> buffer(1, (int) reader->lengthInSamples);
    if (!reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, false))
        return false;
    samples.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples());
    sampleRate = reader->sampleRate;
    return true;
}

juce::Result BassProfileStore::writeAtomically(const juce::File& target, const juce::MemoryBlock& data)
{
    if (const auto r = directory.createDirectory(); r.failed())
        return r;
    const auto temp = target.getSiblingFile(target.getFileName() + ".tmp-" + juce::Uuid().toString().substring(0, 8));
    bool written = false;
    {
        juce::FileOutputStream out(temp);
        if (out.openedOk() && out.write(data.getData(), data.getSize()))
        {
            out.flush();
            written = out.getStatus().wasOk();
        }
    }
    if (written && beforeCommitForTesting && !beforeCommitForTesting(temp))
        written = false;
    if (!written || !temp.replaceFileIn(target))
    {
        temp.deleteFile();
        return juce::Result::fail("Couldn't write " + target.getFullPathName());
    }
    return juce::Result::ok();
}
} // namespace umbriel::state
