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

#if JUCE_LINUX && JUCE_USE_CURL && JUCE_LOAD_CURL_SYMBOLS_LAZILY
// JUCE opens libcurl on first use and, when it isn't installed, uses a null symbol table inside WebInputStream
// (juce_Network_curl.cpp). So it's opened here first, by the same names, and every symbol JUCE loads is checked: no
// libcurl is a connect failure, not a crash. The handle is never closed, so libcurl stays loaded for the process.
bool libcurlAvailable()
{
    static const bool available = []
    {
        static juce::DynamicLibrary* const pinned = new juce::DynamicLibrary();
        for (const char* name : { "libcurl.so", "libcurl.so.4", "libcurl.so.3", "libcurl-gnutls.so.4", "libcurl-gnutls.so.3" })
            if (pinned->open(name))
                break;
        for (const char* symbol : { "curl_easy_init", "curl_easy_setopt", "curl_easy_cleanup", "curl_easy_getinfo",
                                    "curl_multi_add_handle", "curl_multi_cleanup", "curl_multi_fdset",
                                    "curl_multi_info_read", "curl_multi_init", "curl_multi_perform",
                                    "curl_multi_remove_handle", "curl_multi_timeout", "curl_slist_append",
                                    "curl_slist_free_all", "curl_version_info" })
            if (pinned->getFunction(symbol) == nullptr)
                return false;
        return true;
    }();
    return available;
}
#endif
} // namespace

HttpResponse JuceTransport::perform(const HttpRequest& request, const CancelToken& cancel, const BodySink& sink,
                                    const ProgressFn& progress)
{
    HttpResponse response;
    response.failure = HttpResponse::Failure::cancelled;
    if (cancel.isCancelled())
        return response;
#if JUCE_LINUX && JUCE_USE_CURL && JUCE_LOAD_CURL_SYMBOLS_LAZILY
    if (!libcurlAvailable())
    {
        response.failure = HttpResponse::Failure::connect;
        return response;
    }
#endif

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
    // libcurl (Linux) can finish a short transfer inside connect() and flag it as an error, a body cut short of its
    // Content-Length for one; with a status line in hand, what arrived is read and the checks below call it incomplete.
    if (!connected || (stream.isError() && stream.getStatusCode() <= 0))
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
    // A transfer error (libcurl reports one for a cut-short body, also when no length was announced) is never complete.
    if (stream.isError() || (total >= 0 && received < total))
    {
        response.failure = HttpResponse::Failure::incomplete;
        return response;
    }
    response.failure = HttpResponse::Failure::none;
    return response;
}
} // namespace umbriel::net
