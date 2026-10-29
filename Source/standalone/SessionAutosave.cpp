// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "SessionAutosave.h"

#include <cstring>

namespace umbriel::standalone
{
namespace
{
constexpr char magic[4] = { 'U', 'B', 'A', 'S' };
constexpr std::uint32_t formatVersion = 1;
constexpr size_t headerSize = 4 + 4 + 8 + 8 + 4 + 8;

const juce::String markerRunning = "running";
const juce::String markerRecovering = "recovering";

template <typename T>
T readLittleEndian(const std::uint8_t* p) noexcept
{
    std::uint64_t value = 0;
    for (size_t i = 0; i < sizeof(T); ++i)
        value |= (std::uint64_t) p[i] << (8 * i);
    return (T) value;
}

template <typename T>
void writeLittleEndian(juce::MemoryOutputStream& out, T value)
{
    for (size_t i = 0; i < sizeof(T); ++i)
        out.writeByte((char) (std::uint8_t) ((std::uint64_t) value >> (8 * i)));
}
} // namespace

juce::String RecoveryPlan::notice() const
{
    switch (action)
    {
        case Action::restore:
            if (!autosave.has_value())
                return {};
            return "Recovered your session from " + autosave->savedAt.toString(true, true, false)
                 + (usedPreviousCopy ? " (the newest autosave was damaged, so this is the copy before it)." : ".");
        case Action::defaults:
            return "Umbriel Bass didn't close properly last time and no autosave could be read, so it started with "
                   "default settings.";
        case Action::crashLoopGuard:
            return "Umbriel Bass closed unexpectedly right after recovering your session, so it started with default "
                   "settings this time.";
        case Action::none:
            break;
    }
    return {};
}

SessionAutosave::SessionAutosave(juce::File rootDirectory, Validator validatorToUse, int minInterval)
    : root(std::move(rootDirectory)), validator(std::move(validatorToUse)), minIntervalMs(minInterval)
{
}

juce::File SessionAutosave::defaultDirectory()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel Bass")
        .getChildFile("standalone");
}

std::uint64_t SessionAutosave::hash(const void* data, size_t size) noexcept
{
    // FNV-1a, 64-bit: detects damage, not tampering.
    std::uint64_t h = 14695981039346656037ull;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        h ^= bytes[i];
        h *= 1099511628211ull;
    }
    return h;
}

std::optional<Autosave> SessionAutosave::read(const juce::File& file) const
{
    juce::MemoryBlock data;
    if (!file.existsAsFile() || !file.loadFileAsData(data) || data.getSize() < headerSize)
        return std::nullopt;

    const auto* p = static_cast<const std::uint8_t*>(data.getData());
    if (std::memcmp(p, magic, sizeof(magic)) != 0 || readLittleEndian<std::uint32_t>(p + 4) != formatVersion)
        return std::nullopt;

    Autosave result;
    result.sequence = readLittleEndian<std::uint64_t>(p + 8);
    result.savedAt = juce::Time(readLittleEndian<std::int64_t>(p + 16));
    const auto size = (size_t) readLittleEndian<std::uint32_t>(p + 24);
    const auto expectedHash = readLittleEndian<std::uint64_t>(p + 28);
    if (size == 0 || size != data.getSize() - headerSize || hash(p + headerSize, size) != expectedHash)
        return std::nullopt;

    result.state.append(p + headerSize, size);
    if (validator && !validator(result.state))
        return std::nullopt;

    result.file = file;
    return result;
}

std::optional<Autosave> SessionAutosave::newestValid(bool* usedPrevious) const
{
    auto newest = read(newestFile());
    auto previous = read(previousFile());
    const bool pickPrevious = previous.has_value() && (!newest.has_value() || previous->sequence > newest->sequence);
    if (usedPrevious != nullptr)
        *usedPrevious = pickPrevious;
    return pickPrevious ? previous : newest;
}

bool SessionAutosave::writeMarker(const juce::String& status)
{
    return root.createDirectory() && markerFile().replaceWithText(status);
}

RecoveryPlan SessionAutosave::beginSession()
{
    RecoveryPlan plan;
    const auto marker = markerFile();
    if (marker.existsAsFile())
    {
        if (marker.loadFileAsString().trim() == markerRecovering)
            plan.action = RecoveryPlan::Action::crashLoopGuard;
        else if (auto autosave = newestValid(&plan.usedPreviousCopy))
        {
            plan.action = RecoveryPlan::Action::restore;
            plan.autosave = std::move(autosave);
        }
        else
            plan.action = RecoveryPlan::Action::defaults;
    }
    if (plan.action != RecoveryPlan::Action::restore)
        plan.usedPreviousCopy = false;

    // Seed change detection and sequence numbers from what's on disk, damaged files aside.
    for (const auto& file : { newestFile(), previousFile() })
        if (const auto existing = read(file))
            lastSequence = juce::jmax(lastSequence, existing->sequence);
    if (const auto newest = newestValid())
        lastWrittenHash = hash(newest->state.getData(), newest->state.getSize());

    writeMarker(plan.action == RecoveryPlan::Action::restore ? markerRecovering : markerRunning);
    return plan;
}

void SessionAutosave::markSessionStable()
{
    if (markerFile().existsAsFile())
        writeMarker(markerRunning);
}

SessionAutosave::TickResult SessionAutosave::flushFinalState(const juce::MemoryBlock& finalState, juce::int64 nowMs)
{
    markSessionStable();
    lastAttemptMs.reset(); // the interval doesn't apply to the final state
    return tick(finalState, nowMs);
}

void SessionAutosave::markCleanExit()
{
    markerFile().deleteFile();
}

void shutDownCleanly(SessionAutosave& autosave, const juce::MemoryBlock& finalState, juce::int64 nowMs,
                     const std::function<bool()>& teardown)
{
    autosave.flushFinalState(finalState, nowMs);
    const bool saved = teardown ? teardown() : true;
    if (saved)
        autosave.markCleanExit();
}

SessionAutosave::TickResult SessionAutosave::tick(const juce::MemoryBlock& state, juce::int64 nowMs)
{
    if (state.getSize() == 0)
        return TickResult::unchanged;

    const auto h = hash(state.getData(), state.getSize());
    if (lastWrittenHash == h)
        return TickResult::unchanged;
    if (lastAttemptMs.has_value() && nowMs - *lastAttemptMs < minIntervalMs)
        return TickResult::deferred;

    lastAttemptMs = nowMs;
    if (!write(state))
        return TickResult::failed;
    lastWrittenHash = h;
    return TickResult::written;
}

bool SessionAutosave::write(const juce::MemoryBlock& state)
{
    if (!root.createDirectory())
        return false;

    const auto sequence = lastSequence + 1;
    juce::MemoryOutputStream out;
    out.write(magic, sizeof(magic));
    writeLittleEndian<std::uint32_t>(out, formatVersion);
    writeLittleEndian<std::uint64_t>(out, sequence);
    writeLittleEndian<std::int64_t>(out, juce::Time::getCurrentTime().toMilliseconds());
    writeLittleEndian<std::uint32_t>(out, (std::uint32_t) state.getSize());
    writeLittleEndian<std::uint64_t>(out, hash(state.getData(), state.getSize()));
    out.write(state.getData(), state.getSize());

    const auto temp = tempFile();
    if (failAt == FailAt::tempWrite)
    {
        // What a crash or a full disk mid-write leaves behind: a truncated temp file.
        temp.replaceWithData(out.getData(), out.getDataSize() / 2);
        return false;
    }
    if (!temp.replaceWithData(out.getData(), out.getDataSize()) || !read(temp).has_value())
    {
        temp.deleteFile();
        return false;
    }

    // Keep the last good copy: only a valid newest autosave replaces the previous one, itself via a temp file.
    if (read(newestFile()).has_value())
    {
        const auto previousTemp = root.getChildFile("autosave.prev.tmp");
        if (newestFile().copyFileTo(previousTemp))
            previousTemp.replaceFileIn(previousFile());
        previousTemp.deleteFile();
    }

    if (failAt == FailAt::replace || !temp.replaceFileIn(newestFile()))
        return false;

    lastSequence = sequence;
    return true;
}
} // namespace umbriel::standalone
