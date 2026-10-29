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
    SlotInfo info;
    switch (reference.status)
    {
        case SlotStatus::empty:
            break;
        case SlotStatus::loaded:
        case SlotStatus::changed: // plays the file at the saved path, which no longer matches the saved hash
        {
            info.state = SlotState::loaded;
            const auto description = processor.getDescription(slot);
            info.name = description.upToFirstOccurrenceOf("\n", false, false);
            info.detail = description.fromFirstOccurrenceOf("\n", false, false).replaceCharacter('\n', ' ');
            if (reference.status == SlotStatus::changed)
                info.detail = "This file changed since the session was saved. " + info.detail;
            if (slot == Slot::model)
                if (const auto error = processor.getQualityError(); error.isNotEmpty())
                    info.detail << " (" << error << ")";
            break;
        }
        case SlotStatus::missing:
        case SlotStatus::failed:
            info.state = SlotState::missing;
            info.name = reference.reference.fileHint.isNotEmpty()
                            ? reference.reference.fileHint
                            : umbriel::state::fileNameOfSavedPath(reference.reference.path);
            info.detail = reference.status == SlotStatus::missing ? "File not found: " + reference.reference.path
                                                                  : "Didn't load: " + reference.reference.path;
            break;
    }
    return info;
}

juce::String UiModel::loadFile(Slot slot, const juce::File& file)
{
    return processor.loadFile(slot, file);
}

void UiModel::clear(Slot slot)
{
    processor.clear(slot);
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
} // namespace umbriel::ui
