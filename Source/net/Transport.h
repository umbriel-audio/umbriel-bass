// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

#include <juce_core/juce_core.h>

// The HTTP seam of the TONE3000 service (N21). Everything above it (allow-list, redirects, tokens, downloads) is
// plain code the tests drive through a scripted Transport; JuceTransport is the only class that touches the network.
// Never call a Transport on the audio thread or the message thread: perform() blocks.
namespace umbriel::net
{
// A shared cancel flag: copies observe the same flag. Cheap to check from any thread. Code blocked inside a call it
// can't poll (a socket read) registers a callback that interrupts that call when the token is cancelled.
class CancelToken
{
    struct State
    {
        std::atomic<bool> flag { false };
        std::mutex mutex; // guards callbacks; held while they run, so unregistering waits for a running one
        std::map<int, std::function<void()>> callbacks;
        int nextId = 0;
    };

public:
    // Unregisters on destruction, waiting for the callback if it's running right now on the cancelling thread.
    class Registration
    {
    public:
        Registration() = default;
        Registration(std::shared_ptr<State> s, int i) : state(std::move(s)), id(i) {}
        Registration(Registration&& other) noexcept : state(std::move(other.state)), id(other.id) {}
        Registration& operator=(Registration&&) = delete;
        Registration(const Registration&) = delete;
        ~Registration()
        {
            if (state == nullptr)
                return;
            std::lock_guard lock(state->mutex);
            state->callbacks.erase(id);
        }

    private:
        std::shared_ptr<State> state;
        int id = -1;
    };

    void cancel() const
    {
        std::lock_guard lock(state->mutex);
        if (state->flag.exchange(true))
            return;
        for (auto& [id, fn] : state->callbacks)
            fn();
        state->callbacks.clear();
    }
    bool isCancelled() const noexcept { return state->flag.load(); }

    // `fn` runs once on the thread that calls cancel(), or right here if the token is already cancelled. It must be
    // quick, thread-safe, and must not touch this token.
    [[nodiscard]] Registration onCancel(std::function<void()> fn) const
    {
        std::lock_guard lock(state->mutex);
        if (state->flag.load())
        {
            fn();
            return {};
        }
        const int id = state->nextId++;
        state->callbacks.emplace(id, std::move(fn));
        return { state, id };
    }

private:
    std::shared_ptr<State> state = std::make_shared<State>();
};

struct HttpRequest
{
    juce::String method { "GET" }; // GET or POST
    juce::String url;
    juce::StringPairArray headers; // name -> value
    juce::String contentType; // for a body
    juce::MemoryBlock body;
    int connectTimeoutMs = 15000;
    int deadlineMs = 60000; // the whole request, connect to last byte: a stalled body can't pin a thread
    juce::int64 maxResponseBytes = 1024 * 1024; // the transport stops reading beyond this (tooLarge)
};

struct HttpResponse
{
    enum class Failure
    {
        none, // a status and a body arrived (any status, including 3xx and errors)
        connect, // no response (DNS, TLS, refused, connect timeout)
        cancelled,
        timedOut, // the deadline passed while reading
        tooLarge, // more than maxResponseBytes arrived; reading stopped there
        sinkFailed, // the body sink refused bytes (e.g. disk full)
        incomplete // the connection ended (or a read timed out) before the Content-Length the server announced
    };

    Failure failure = Failure::connect;
    int status = 0;
    juce::StringPairArray headers;
    juce::MemoryBlock body; // empty when a sink took a 2xx body

    bool arrived() const { return failure == Failure::none; }
    juce::String header(const juce::String& name) const
    {
        for (int i = 0; i < headers.size(); ++i)
            if (headers.getAllKeys()[i].equalsIgnoreCase(name))
                return headers.getAllValues()[i];
        return {};
    }
};

// Receives a 2xx body in chunks instead of memory; returns false to abort (sinkFailed).
using BodySink = std::function<bool(const void* data, size_t size)>;
// Bytes received so far and the expected total (-1 if unknown). Called on the transport's thread.
using ProgressFn = std::function<void(juce::int64 received, juce::int64 total)>;

class Transport
{
public:
    virtual ~Transport() = default;

    // One HTTP exchange. Contract (the scripted fake and JuceTransport both keep it):
    //  - never follows redirects: a 3xx comes back as is, with its Location header;
    //  - stops with tooLarge as soon as the body would exceed maxResponseBytes (Content-Length is never trusted);
    //  - with a sink, only a 2xx body goes to the sink; any other body lands in `body` (still capped);
    //  - returns `cancelled` promptly once `cancel` fires, including from inside a blocked connect or read (a real
    //    transport interrupts that call through cancel.onCancel; polling between chunks isn't enough);
    //  - never reports a body shorter than an announced Content-Length as complete (incomplete).
    virtual HttpResponse perform(const HttpRequest& request, const CancelToken& cancel, const BodySink& sink,
                                 const ProgressFn& progress) = 0;
};

// The production transport: juce::WebInputStream (WinINet/Schannel on Windows, NSURLSession on macOS), whose
// thread-safe cancel() is wired to the cancel token so a stalled connect or read ends at once rather than at the
// connect timeout. On Linux, HTTPS needs libcurl (JUCE_USE_CURL); the plugin builds with JUCE_USE_CURL=0 today, so
// there only plain http works (the tests' loopback server) and every TONE3000 request fails with `connect` until N22
// turns curl on (lazily loaded).
class JuceTransport : public Transport
{
public:
    HttpResponse perform(const HttpRequest& request, const CancelToken& cancel, const BodySink& sink,
                         const ProgressFn& progress) override;
};
} // namespace umbriel::net
