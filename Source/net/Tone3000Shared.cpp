// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/Tone3000Shared.h"

#include <atomic>

#include "state/ModelStore.h"

namespace umbriel::net
{
namespace
{
std::atomic<int> liveCount { 0 };

// The store's TONE3000 entries (model files whose recorded source is tone3000) not in `keep`.
juce::Array<juce::File> downloadedEntries(const juce::File& storeRoot, const juce::StringArray& keep)
{
    juce::Array<juce::File> entries;
    if (!storeRoot.isDirectory())
        return entries;
    state::ModelStore store(storeRoot);
    for (const auto& file : storeRoot.findChildFiles(juce::File::findFiles, false, "*.nam;*.wav"))
    {
        const auto sha = file.getFileNameWithoutExtension();
        if (state::ModelStore::isValidSha256(sha) && !keep.contains(sha)
            && store.info(sha).source == state::sources::tone3000)
            entries.add(file);
    }
    return entries;
}
} // namespace

Tone3000Shared::Tone3000Shared() : config(Tone3000Config::fromEnvironment())
{
    ++liveCount;
}

Tone3000Shared::~Tone3000Shared()
{
    std::unique_ptr<Tone3000Service> last;
    {
        std::lock_guard lock(mutex);
        last = std::move(service);
    }
    last.reset(); // cancels everything and waits (bounded) for the workers; no callback runs after this
    --liveCount;
}

bool Tone3000Shared::isConfigured() const
{
    std::lock_guard lock(mutex);
    if (overridden)
        return service != nullptr && service->isConfigured();
    return config.publishableKey.trim().isNotEmpty();
}

Tone3000Service* Tone3000Shared::get()
{
    std::lock_guard lock(mutex);
    if (overridden)
        return service.get();
    if (service == nullptr && config.publishableKey.trim().isNotEmpty())
        service = std::make_unique<Tone3000Service>(config, Tone3000Service::defaultDependencies());
    return service.get();
}

bool Tone3000Shared::isSignedIn()
{
    if (!isConfigured())
        return false;
    auto* s = get();
    return s != nullptr && s->hasStoredSignIn();
}

void Tone3000Shared::setServiceForTesting(std::unique_ptr<Tone3000Service> replacement)
{
    std::unique_ptr<Tone3000Service> old;
    {
        std::lock_guard lock(mutex);
        old = std::move(service);
    }
    old.reset();
    std::lock_guard lock(mutex);
    service = std::move(replacement);
    overridden = true;
}

int Tone3000Shared::liveCountForTesting() { return liveCount.load(); }

Tone3000Shared::InUseRegistration::InUseRegistration(Tone3000Shared& shared, HashProvider provider) : owner(shared)
{
    std::lock_guard lock(owner.inUseMutex);
    id = owner.nextInUseId++;
    owner.inUse.emplace(id, std::move(provider));
}

Tone3000Shared::InUseRegistration::~InUseRegistration()
{
    std::lock_guard lock(owner.inUseMutex);
    owner.inUse.erase(id);
}

juce::StringArray Tone3000Shared::hashesInUse() const
{
    juce::StringArray hashes;
    std::lock_guard lock(inUseMutex);
    for (const auto& entry : inUse)
        if (entry.second)
            hashes.addArray(entry.second());
    hashes.removeEmptyStrings();
    hashes.removeDuplicates(false);
    return hashes;
}

int countDownloadedModels(const juce::File& storeRoot, const juce::StringArray& keep)
{
    return downloadedEntries(storeRoot, keep).size();
}

int clearDownloadedModels(const juce::File& storeRoot, const juce::StringArray& keep)
{
    int removed = 0;
    for (const auto& file : downloadedEntries(storeRoot, keep))
        removed += file.deleteFile() ? 1 : 0;
    return removed;
}
} // namespace umbriel::net
