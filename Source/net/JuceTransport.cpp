// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/Transport.h"

namespace umbriel::net
{
namespace
{
// Stops a POST body upload between chunks; the cancel registration below covers everything else.
struct UploadListener final : juce::WebInputStream::Listener
{
    explicit UploadListener(const CancelToken& t) : token(t) {}
    bool postDataSendProgress(juce::WebInputStream&, int, int) override { return !token.isCancelled(); }
    const CancelToken& token;
};
} // namespace

HttpResponse JuceTransport::perform(const HttpRequest& request, const CancelToken& cancel, const BodySink& sink,
                                    const ProgressFn& progress)
{
    HttpResponse response;
    response.failure = HttpResponse::Failure::cancelled;
    if (cancel.isCancelled())
        return response;

    const auto start = juce::Time::getMillisecondCounterHiRes();
    const bool isPost = request.method.equalsIgnoreCase("POST");

    juce::URL url(request.url);
    if (request.body.getSize() > 0)
        url = url.withPOSTData(request.body);

    juce::String headerText;
    for (int i = 0; i < request.headers.size(); ++i)
        headerText << request.headers.getAllKeys()[i] << ": " << request.headers.getAllValues()[i] << "\r\n";
    if (request.contentType.isNotEmpty())
        headerText << "Content-Type: " << request.contentType << "\r\n";

    // A WebInputStream we own (not URL::createInputStream) so its thread-safe cancel() can reach a blocked connect
    // or read: WinINet applies the connect timeout to every receive, so polling the token between reads would leave a
    // stalled body pinning this thread for that long, and a pool shutdown would then force-kill it inside WinINet.
    juce::WebInputStream stream(url, isPost);
    stream.withExtraHeaders(headerText)
        .withConnectionTimeout(request.connectTimeoutMs)
        .withNumRedirectsToFollow(0) // redirects are checked against the allow-list above us
        .withCustomRequestCommand(isPost ? "POST" : "GET");

    // Declared after the stream, so it unregisters first: once it's gone no cancel can touch the stream.
    const auto interrupt = cancel.onCancel([&stream] { stream.cancel(); });

    UploadListener listener(cancel);
    const bool connected = stream.connect(&listener);
    if (cancel.isCancelled())
        return response;
    if (!connected || stream.isError())
    {
        response.failure = HttpResponse::Failure::connect;
        return response;
    }

    response.status = stream.getStatusCode();
    response.headers = stream.getResponseHeaders();
    const bool toSink = sink != nullptr && response.status >= 200 && response.status < 300;
    const auto total = stream.getTotalLength();

    juce::HeapBlock<char> buffer(8192);
    juce::int64 received = 0;
    for (;;)
    {
        if (cancel.isCancelled())
            return response;
        if (juce::Time::getMillisecondCounterHiRes() - start > request.deadlineMs)
        {
            response.failure = HttpResponse::Failure::timedOut;
            return response;
        }
        const int read = stream.read(buffer.getData(), 8192);
        if (read <= 0)
            break;
        if (received + read > request.maxResponseBytes)
        {
            response.failure = HttpResponse::Failure::tooLarge;
            return response;
        }
        received += read;
        if (toSink)
        {
            if (!sink(buffer.getData(), (size_t) read))
            {
                response.failure = HttpResponse::Failure::sinkFailed;
                return response;
            }
        }
        else
        {
            response.body.append(buffer.getData(), (size_t) read);
        }
        if (progress)
            progress(received, total);
        if (stream.isExhausted())
            break;
    }

    // A cancelled or timed-out read looks like the end of the body; neither may pass as a complete response.
    if (cancel.isCancelled())
        return response;
    if (total >= 0 && received < total)
    {
        response.failure = HttpResponse::Failure::incomplete;
        return response;
    }
    response.failure = HttpResponse::Failure::none;
    return response;
}
} // namespace umbriel::net
