// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>

#include "net/Tone3000Service.h"

// The process-wide TONE3000 session (N22). Every plugin instance holds it through a juce::SharedResourcePointer, so
// all instances in a host share one sign-in, one token cache and one worker pool. It is created with the first
// instance and destroyed with the last: the service's destructor cancels every request, drops every queued callback
// and waits up to 5 s for its worker threads. A job that still hasn't stopped by then (say, a transport call stuck in
// the OS network stack that ignores the cancel) is leaked on purpose, thread and all, rather than force-killed (which
// can leave the network stack's locks held). That thread then outlives the instance and, if the host unloads the
// binary meanwhile, the code it runs: a bounded wait, not a guarantee.
//
// The service itself is built lazily, on first use, and only when a publishable key is configured: an instance that
// never touches TONE3000, or a build without a key, starts no thread and never touches the network.
namespace umbriel::net
{
class Tone3000Shared
{
public:
    Tone3000Shared();
    ~Tone3000Shared();

    // A publishable key is configured (or a test installed a service). Cheap; no thread is started.
    bool isConfigured() const;
    // The shared service, built on first call; nullptr when not configured. Message thread.
    Tone3000Service* get();
    // Signed in (tokens are stored); false when not configured. Never blocks on the network.
    bool isSignedIn();

    // Test seam: replaces the service (and its dependencies) for every holder in the process until the last holder
    // goes. The old service, if any, is destroyed first.
    void setServiceForTesting(std::unique_ptr<Tone3000Service> service);
    // How many shared sessions exist in this process right now (0 or 1).
    static int liveCountForTesting();

    // The models every live instance in this process uses, so "Clear downloaded TONE3000 models" in one instance
    // never deletes a store file another instance plays (or will look for when its project reopens). Each processor
    // holds one registration for its lifetime; its provider returns its slots' hashes. Any thread; providers run
    // under the registry lock, so a registration's destructor waits for a call in progress.
    using HashProvider = std::function<juce::StringArray()>;
    class InUseRegistration
    {
    public:
        InUseRegistration(Tone3000Shared& shared, HashProvider provider);
        ~InUseRegistration();

    private:
        Tone3000Shared& owner;
        int id = 0;
        JUCE_DECLARE_NON_COPYABLE(InUseRegistration)
    };
    juce::StringArray hashesInUse() const;

private:
    mutable std::mutex mutex;
    Tone3000Config config;
    bool overridden = false;
    std::unique_ptr<Tone3000Service> service;

    mutable std::mutex inUseMutex; // never held together with `mutex`
    std::map<int, HashProvider> inUse;
    int nextInUseId = 0;
};

// "Clear downloaded TONE3000 models": deletes the store entries recorded with source tone3000 whose hash isn't in
// `keep` (the models every live instance uses: Tone3000Shared::hashesInUse()). The source markers stay, so a model downloaded again is still never
// embedded. Returns how many entries were deleted. Message thread (file I/O; no network).
int clearDownloadedModels(const juce::File& storeRoot, const juce::StringArray& keep);
// How many tone3000 entries clearDownloadedModels() would delete (for the confirmation).
int countDownloadedModels(const juce::File& storeRoot, const juce::StringArray& keep);
} // namespace umbriel::net
