// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>

#include "net/Transport.h"

// The OAuth redirect target (RFC 8252 §7.3): an HTTP listener on 127.0.0.1 at a port the OS picks, alive only while
// a sign-in waits. It accepts exactly one valid callback (GET /callback with the expected `state`), answers every
// other request with an error page and keeps waiting, and closes itself after the valid callback, a timeout or a
// cancel, so a second callback finds nothing listening. Pages are static text: nothing from the request is echoed.
// awaitCallback() blocks a worker thread, polling the cancel token every 50 ms.
namespace umbriel::net
{
class LoopbackListener
{
public:
    LoopbackListener() = default;
    ~LoopbackListener();

    // Binds 127.0.0.1 on an OS-chosen port. False if no socket could be opened.
    bool open();
    int getPort() const { return port; }
    juce::String redirectUri() const { return "http://127.0.0.1:" + juce::String(port) + "/callback"; }

    struct Callback
    {
        enum class Outcome
        {
            code, // a valid callback carrying an authorization code
            denied, // a valid callback carrying `error` (e.g. access_denied)
            canceledByUser, // a valid callback with canceled=true (the TONE3000 menubar's close)
            timedOut,
            cancelled, // our cancel token
            failed // the listener couldn't run
        };
        Outcome outcome = Outcome::failed;
        juce::String code, toneId, error;
    };

    Callback awaitCallback(const juce::String& expectedState, int timeoutMs, const CancelToken& cancel);
    void close();

    // Requests that were answered with an error page (wrong path, wrong state, malformed).
    int getRejectedCount() const { return rejected.load(); }

private:
    std::unique_ptr<juce::StreamingSocket> socket;
    int port = 0;
    std::atomic<int> rejected { 0 };
};
} // namespace umbriel::net
