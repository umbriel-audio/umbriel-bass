// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "UiModel.h"

namespace umbriel::ui
{
UiModel::UiModel(UmbrielProcessor& p, Lookup customLookup) : processor(p), lookup(std::move(customLookup))
{
    if (!lookup)
        lookup = [&p](const juce::String& id) { return p.parameters.getParameter(id); };
    lastNanTrips = processor.getNanTripCount();
}

juce::RangedAudioParameter* UiModel::findParameter(const juce::String& id) const
{
    return lookup(id);
}

float UiModel::getValue(const juce::String& id) const
{
    if (auto* parameter = findParameter(id))
        return parameter->convertFrom0to1(parameter->getValue());
    if (const auto* spec = umbriel::params::find(id))
        return spec->defaultValue;
    return 0.0f;
}

bool UiModel::isAtDefault(const juce::String& id) const
{
    if (auto* parameter = findParameter(id))
        return std::abs(parameter->getValue() - parameter->getDefaultValue()) < 1.0e-4f;
    return true;
}

void UiModel::setValue(const juce::String& id, float physical)
{
    if (auto* parameter = findParameter(id))
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost(parameter->convertTo0to1(physical));
        parameter->endChangeGesture();
    }
}

void UiModel::applyCompStyleDefaults()
{
    namespace ids = umbriel::params;
    using umbriel::dsp::comp::Character;
    const int style = juce::roundToInt(getValue(ids::compStyle));
    const auto s = umbriel::dsp::comp::styleDefaults(style == 1   ? Character::punch
                                                     : style == 2 ? Character::clean
                                                                  : Character::smooth);
    setValue(ids::compRatio, s.ratio);
    setValue(ids::compKnee, s.kneeDb);
    setValue(ids::compAttack, s.attackMs);
    setValue(ids::compRelease, s.releaseMs);
    setValue(ids::compAutoRelease, s.autoRelease ? 1.0f : 0.0f);
}

const UiModel::Readings& UiModel::poll()
{
    auto& meters = processor.getMeters();
    readings.inputDb = meters.inputPeakDb.exchange(engine::Engine::meterFloorDb);
    readings.outputDb = meters.outputPeakDb.exchange(engine::Engine::meterFloorDb);
    readings.compGainReductionDb = meters.compGainReductionDb.exchange(0.0f);
    readings.limiterReductionDb = meters.limiterReductionDb.exchange(0.0f);
    readings.gateOpen = meters.gateOpen.load();

    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (const int trips = processor.getNanTripCount(); trips != lastNanTrips)
    {
        lastNanTrips = trips;
        nanFlagUntil = now + 3000.0;
    }
    readings.nanFlag = now < nanFlagUntil;
    readings.tuner = processor.getTunerReading();
    return readings;
}

UiModel::SlotInfo UiModel::getSlotInfo(Slot slot) const
{
    using umbriel::state::SlotStatus;
    const auto reference = processor.getSlotReference(slot);
    const auto savedName = reference.reference.fileHint.isNotEmpty()
                               ? reference.reference.fileHint
                               : umbriel::state::fileNameOfSavedPath(reference.reference.path);
    SlotInfo info;
    auto& note = relinkNotes[(size_t) slot];
    if (note.text.isNotEmpty() && !(note.forReference == reference))
        note = {}; // the slot changed since Locate..., however it changed
    info.note = note.text;
    switch (reference.status)
    {
        case SlotStatus::empty:
            break;
        case SlotStatus::loaded:
        case SlotStatus::changed: // plays the file at the saved path, which no longer matches the saved hash
        {
            info.state = reference.status == SlotStatus::changed ? SlotState::changed : SlotState::loaded;
            const auto description = processor.getDescription(slot);
            info.name = description.upToFirstOccurrenceOf("\n", false, false);
            info.detail = description.fromFirstOccurrenceOf("\n", false, false).replaceCharacter('\n', ' ');
            {
                const auto dot = NamModel::descriptionSeparator();
                const auto rest = info.detail.fromFirstOccurrenceOf(dot, false, false);
                info.summary = info.detail.upToFirstOccurrenceOf(dot, false, false)
                               + (rest.isNotEmpty() ? dot + rest.upToFirstOccurrenceOf(dot, false, false) : juce::String());
            }
            if (reference.status == SlotStatus::changed)
                info.detail = "This file changed since the session was saved. " + info.detail;
            else if (reference.origin == umbriel::state::ModelOrigin::store)
                info.detail = "Playing the saved copy. " + info.detail;
            if (slot == Slot::model)
                if (const auto error = processor.getQualityError(); error.isNotEmpty())
                    info.detail << " (" << error << ")";
            break;
        }
        case SlotStatus::missing:
            info.state = SlotState::missing;
            info.name = savedName;
            info.detail = "File not found: " + reference.reference.path;
            break;
        case SlotStatus::failed:
            info.state = SlotState::failed;
            info.name = savedName;
            info.detail = "Didn't load: " + (reference.error.isNotEmpty() ? reference.error : reference.reference.path);
            break;
    }
    return info;
}

juce::String UiModel::loadFile(Slot slot, const juce::File& file)
{
    const auto error = processor.loadFile(slot, file);
    if (error.isEmpty())
        relinkNotes[(size_t) slot] = {};
    return error;
}

juce::String UiModel::relink(Slot slot, const juce::File& file)
{
    // Only a reference with a hash can say the chosen file differs (relink() reports no match without one).
    const bool hadHash = umbriel::state::ModelStore::isValidSha256(processor.getSlotReference(slot).reference.sha256);
    const auto result = processor.relink(slot, file);
    if (result.error.isNotEmpty())
        return result.error;
    auto& note = relinkNotes[(size_t) slot];
    note = {};
    if (hadHash && !result.matchedReference)
        note = { "This isn't the file the session was saved with, so the tone may differ.",
                 processor.getSlotReference(slot) };
    return {};
}

juce::String UiModel::useChangedFile(Slot slot)
{
    const auto path = processor.getSlotStatus(slot).originalPath;
    if (path.isEmpty() || !juce::File::isAbsolutePath(path))
        return "The session's file path isn't known.";
    const auto error = processor.relink(slot, juce::File(path)).error;
    if (error.isEmpty())
        relinkNotes[(size_t) slot] = {}; // the player chose this file knowingly
    return error;
}

void UiModel::reconnect(Slot slot)
{
    relinkNotes[(size_t) slot] = {};
    processor.reconnect(slot);
}

void UiModel::clear(Slot slot)
{
    relinkNotes[(size_t) slot] = {};
    processor.clear(slot);
}

bool UiModel::getEmbedModelsInSession() const
{
    return processor.getEmbedModelsInSession();
}

void UiModel::setEmbedModelsInSession(bool embed)
{
    processor.setEmbedModelsInSession(embed);
}

bool UiModel::isQualityAvailable() const
{
    return processor.isModelSlimmable();
}

juce::String UiModel::getQualityError() const
{
    return processor.getQualityError();
}

juce::String UiModel::formatDb(float db)
{
    return db <= engine::Engine::meterFloorDb + 1.0f ? juce::String("-inf") : juce::String(db, 1);
}

// ---- N14b: bass profiles and calibration ----------------------------------------------------------------------

std::vector<UiModel::ProfileEntry> UiModel::listProfiles() const
{
    std::vector<ProfileEntry> entries;
    for (const auto& p : processor.listProfiles())
        entries.push_back({ p.id, p.name, p.calibrated });
    return entries;
}

juce::String UiModel::getActiveProfileId() const
{
    return processor.getActiveCalibration().profileId;
}

juce::String UiModel::getActiveProfileName() const
{
    const auto c = processor.getActiveCalibration();
    return c.profileId.isNotEmpty() ? c.profileName : juce::String("No bass profile");
}

bool UiModel::isCalibrated() const
{
    return processor.getActiveCalibration().calibrated;
}

juce::String UiModel::selectProfile(const juce::String& id)
{
    const auto r = processor.selectProfile(id);
    return r.failed() ? r.getErrorMessage() : juce::String();
}

juce::String UiModel::renameProfile(const juce::String& id, const juce::String& newName)
{
    const auto r = processor.renameProfile(id, newName);
    return r.failed() ? r.getErrorMessage() : juce::String();
}

juce::String UiModel::deleteProfile(const juce::String& id)
{
    const auto r = processor.deleteProfile(id);
    return r.failed() ? r.getErrorMessage() : juce::String();
}

juce::String UiModel::saveCalibratedProfile(const juce::String& name, umbriel::state::Pickups pickups,
                                            const umbriel::analysis::CalibrationResult& result,
                                            const std::vector<float>& loudestNote, juce::String* newId)
{
    const auto r = processor.saveCalibratedProfile(name, pickups, result, loudestNote, newId);
    return r.failed() ? r.getErrorMessage() : juce::String();
}

// ==== Listen modes and the sonar tap ============================================================================
void UiModel::setListenMode(ListenMode mode)
{
    processor.setListenMode(mode);
}

UiModel::ListenMode UiModel::getListenMode() const
{
    return processor.getListenMode();
}

int UiModel::readSonar(float* dest, int maxSamples)
{
    if (sonarSource)
        return sonarSource(dest, maxSamples);
    return processor.readSonar(dest, maxSamples);
}
// ==== end listen modes and sonar ================================================================================

// ==== F2 spectrum =================================================================================================
int UiModel::readEqSpectrumTap(float* dest, int maxSamples)
{
    if (eqSpectrumSource)
        return eqSpectrumSource(dest, maxSamples);
    return processor.readEqSpectrum(dest, maxSamples);
}
// ==== end F2 spectrum =============================================================================================

// ==== N22 TONE3000 =================================================================================================
void UiModel::signOutOfTone3000()
{
    if (auto* service = getTone3000Service())
        service->signOut();
}

UiModel::Tone3000Recovery UiModel::getTone3000Recovery(Slot slot) const
{
    using umbriel::state::SlotStatus;
    const auto current = processor.getSlotReference(slot);
    Tone3000Recovery recovery;
    const auto& reference = current.reference;
    if ((current.status != SlotStatus::missing && current.status != SlotStatus::failed)
        || reference.source != umbriel::state::sources::tone3000 || reference.toneId <= 0)
        return recovery;
    recovery.available = true;
    recovery.toneId = reference.toneId;
    recovery.modelId = reference.modelId;
    recovery.sha256 = reference.sha256;
    recovery.name = reference.fileHint;
    return recovery;
}

juce::String UiModel::loadTone3000(Slot slot, const juce::File& storeFile, const umbriel::net::Tone& tone,
                                   const umbriel::net::Model& model, const juce::String& savedSha256)
{
    const auto error = processor.loadTone3000(slot, storeFile, tone, model);
    if (error.isNotEmpty())
        return error;
    auto& note = relinkNotes[(size_t) slot];
    note = {};
    const auto now = processor.getSlotReference(slot);
    if (savedSha256.isNotEmpty() && now.reference.sha256 != savedSha256)
        note = { "This isn't the file the session was saved with, so the tone may differ.", now };
    return {};
}

namespace
{
// Every live instance's slots, not just this one's: the store and the TONE3000 session are process-wide. And every
// saved rig's slots (F3): a rig names its models by hash only, so clearing one would leave the rig without it.
juce::StringArray hashesInUse(UmbrielProcessor& processor)
{
    juce::StringArray keep = processor.getTone3000().hashesInUse();
    for (const auto slot : { UmbrielProcessor::Slot::model, UmbrielProcessor::Slot::ir })
        if (const auto sha = processor.getSlotReference(slot).reference.sha256; sha.isNotEmpty())
            keep.addIfNotAlreadyThere(sha);
    for (const auto& entry : processor.getRigLibrary().list())
        for (const auto& slot : entry.rig.slots)
            if (slot.refersToModel())
                keep.addIfNotAlreadyThere(slot.sha256.trim().toLowerCase()); // the store's names are lower-case hex
    return keep;
}
} // namespace

int UiModel::countTone3000Downloads() const
{
    return umbriel::net::countDownloadedModels(processor.getModelStore().getRoot(), hashesInUse(processor));
}

int UiModel::clearTone3000Downloads()
{
    return umbriel::net::clearDownloadedModels(processor.getModelStore().getRoot(), hashesInUse(processor));
}
// ==== end N22 TONE3000 =============================================================================================
// ==== N23 rigs ==================================================================================================
std::vector<UiModel::RigEntry> UiModel::listRigs() const
{
    if (testRigsSet)
        return testRigs;
    std::vector<RigEntry> result;
    for (const auto& e : processor.getRigLibrary().list())
    {
        RigEntry entry;
        entry.id = e.id;
        entry.name = e.rig.name;
        entry.category = e.rig.category;
        entry.description = e.rig.description;
        entry.factory = e.factory;
        entry.needsCapture = std::any_of(e.rig.slots.begin(), e.rig.slots.end(),
                                         [](const umbriel::state::RigSlot& s) { return s.refersToModel(); });
        result.push_back(entry);
    }
    return result;
}

juce::String UiModel::loadRig(const juce::String& id)
{
    if (testRigsSet)
    {
        for (const auto& r : testRigs)
            if (r.id == id)
            {
                if (testRigLoader)
                    if (auto error = testRigLoader(id); error.isNotEmpty())
                        return error;
                testCurrentRig = id;
                return {};
            }
        return "That rig isn't in the library.";
    }
    return processor.loadRigById(id);
}

juce::String UiModel::saveCurrentAsRig(const juce::String& name, juce::String* newId)
{
    auto rig = processor.captureRig(umbriel::state::RigLibrary::cleanName(name));
    if (umbriel::state::RigLibrary::safeFileStem(rig.name).isEmpty())
        return "Give the rig a name";
    // Keeps the description and category of the user rig it overwrites.
    umbriel::state::RigLibraryEntry existing;
    if (processor.getRigLibrary().find(umbriel::state::RigLibrary::userIdFor(rig.name), existing))
    {
        rig.category = existing.rig.category;
        rig.description = existing.rig.description;
    }
    juce::String id;
    if (const auto r = processor.getRigLibrary().saveUserRig(rig, &id); r.failed())
        return r.getErrorMessage();
    umbriel::state::RigLibraryEntry saved;
    processor.setCurrentRig(id, processor.getRigLibrary().find(id, saved) ? saved.rig : rig);
    if (newId != nullptr)
        *newId = id;
    return {};
}

juce::String UiModel::deleteRig(const juce::String& id)
{
    if (const auto r = processor.getRigLibrary().deleteRig(id); r.failed())
        return r.getErrorMessage();
    if (processor.getCurrentRigId() == id)
        processor.clearCurrentRig(); // the sound stays; it is no longer a saved rig
    return {};
}

juce::String UiModel::stepRig(int delta)
{
    const auto rigs = listRigs();
    if (rigs.empty())
        return "No rigs";
    const auto current = processor.getCurrentRigId();
    int index = -1;
    for (size_t i = 0; i < rigs.size(); ++i)
        if (rigs[i].id == current)
            index = (int) i;
    const int count = (int) rigs.size();
    // From no rig (or one no longer listed), > starts at the first rig and < at the last.
    const int next = index < 0 ? (delta >= 0 ? 0 : count - 1) : ((index + delta) % count + count) % count;
    return loadRig(rigs[(size_t) next].id);
}

juce::String UiModel::getCurrentRigId() const
{
    return testRigsSet ? testCurrentRig : processor.getCurrentRigId();
}

juce::String UiModel::getCurrentRigName() const
{
    if (testRigsSet)
    {
        for (const auto& r : testRigs)
            if (r.id == testCurrentRig)
                return r.name;
        return "No rig";
    }
    return processor.getCurrentRigName();
}

bool UiModel::isRigModified() const
{
    return testRigsSet ? false : processor.isRigModified();
}

bool UiModel::userRigExists(const juce::String& name) const
{
    return processor.getRigLibrary().userRigExists(umbriel::state::RigLibrary::cleanName(name));
}
// ==== end N23 rigs ==============================================================================================

// ==== U3 pages ====================================================================================================
UiModel::CalibrationStatus UiModel::getCalibrationStatus() const
{
    const auto c = processor.getActiveCalibration();
    CalibrationStatus s;
    s.calibrated = c.calibrated;
    s.profileName = c.profileId.isNotEmpty() ? c.profileName : juce::String();
    s.gainDb = c.gainDb;
    s.loudestPeakDb = c.loudestPeakDb;
    return s;
}

juce::String UiModel::describeCalibration(const CalibrationStatus& s)
{
    if (s.calibrated)
        return "Calibrated for " + s.profileName + ": gain " + juce::String(s.gainDb >= 0.0 ? "+" : "")
               + juce::String(s.gainDb, 1) + " dB, loudest note at " + juce::String(s.loudestPeakDb, 1) + " dBFS";
    if (s.profileName.isNotEmpty())
        return s.profileName + " is not calibrated: Comp and Drive assume a loudest note of -12 dBFS";
    return "Not calibrated: Comp and Drive assume a loudest note of -12 dBFS";
}

void UiModel::beginGesture(const juce::String& id)
{
    if (auto* parameter = findParameter(id))
        parameter->beginChangeGesture();
}

void UiModel::setValueInGesture(const juce::String& id, float physical)
{
    if (auto* parameter = findParameter(id))
        parameter->setValueNotifyingHost(parameter->convertTo0to1(physical));
}

void UiModel::endGesture(const juce::String& id)
{
    if (auto* parameter = findParameter(id))
        parameter->endChangeGesture();
}

float UiModel::getDefaultValue(const juce::String& id) const
{
    if (auto* parameter = findParameter(id))
        return parameter->convertFrom0to1(parameter->getDefaultValue());
    if (const auto* spec = umbriel::params::find(id))
        return spec->defaultValue;
    return 0.0f;
}
// ==== end U3 pages ================================================================================================
} // namespace umbriel::ui
