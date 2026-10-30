// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/LoopbackListener.h"

#include "net/Pkce.h"

namespace umbriel::net
{
namespace
{
constexpr int maxRequestBytes = 8192;
constexpr int requestReadTimeoutMs = 2000;

double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

// Reads up to the end of the request head ("\r\n\r\n"); empty on timeout, cancel, overflow or a closed connection.
juce::String readRequestHead(juce::StreamingSocket& client, const CancelToken& cancel)
{
    juce::MemoryBlock head;
    const auto deadline = nowMs() + requestReadTimeoutMs;
    char buffer[1024];
    while (nowMs() < deadline && !cancel.isCancelled())
    {
        const int ready = client.waitUntilReady(true, 50);
        if (ready < 0)
            return {};
        if (ready == 0)
            continue;
        const int got = client.read(buffer, (int) sizeof(buffer), false);
        if (got <= 0)
            return {};
        head.append(buffer, (size_t) got);
        if ((int) head.getSize() > maxRequestBytes)
            return {};
        const auto text = head.toString();
        if (text.contains("\r\n\r\n"))
            return text;
    }
    return {};
}

void respond(juce::StreamingSocket& client, int status, const juce::String& reason, const juce::String& message)
{
    const auto body = "<!doctype html><html><head><meta charset=\"utf-8\"><title>Umbriel Bass</title></head>"
                      "<body style=\"font-family:sans-serif;margin:3em\"><p>"
                      + message + "</p></body></html>";
    juce::String reply;
    reply << "HTTP/1.1 " << status << " " << reason << "\r\n"
          << "Content-Type: text/html; charset=utf-8\r\n"
          << "Content-Length: " << (int) body.getNumBytesAsUTF8() << "\r\n"
          << "Cache-Control: no-store\r\n"
          << "Connection: close\r\n\r\n"
          << body;
    client.write(reply.toRawUTF8(), (int) reply.getNumBytesAsUTF8());
}

juce::String decode(const juce::String& text)
{
    return juce::URL::removeEscapeChars(text.replaceCharacter('+', ' '));
}

// Parses a query; false if a key repeats (two `state` values must not let either through).
bool parseQuery(const juce::String& query, juce::StringPairArray& out)
{
    for (const auto& pair : juce::StringArray::fromTokens(query, "&", ""))
    {
        if (pair.isEmpty())
            continue;
        const auto key = decode(pair.upToFirstOccurrenceOf("=", false, false));
        const auto value = decode(pair.fromFirstOccurrenceOf("=", false, false));
        if (out.containsKey(key))
            return false;
        out.set(key, value);
    }
    return true;
}
} // namespace

LoopbackListener::~LoopbackListener()
{
    close();
}

bool LoopbackListener::open()
{
    close();
    auto listener = std::make_unique<juce::StreamingSocket>();
    if (!listener->createListener(0, "127.0.0.1"))
        return false;
    port = listener->getBoundPort();
    if (port <= 0)
        return false;
    socket = std::move(listener);
    return true;
}

void LoopbackListener::close()
{
    if (socket != nullptr)
        socket->close();
    socket.reset();
}

LoopbackListener::Callback LoopbackListener::awaitCallback(const juce::String& expectedState, int timeoutMs,
                                                           const CancelToken& cancel)
{
    Callback result;
    if (socket == nullptr || expectedState.isEmpty())
    {
        result.outcome = Callback::Outcome::failed;
        return result;
    }

    const auto deadline = nowMs() + timeoutMs;
    for (;;)
    {
        if (cancel.isCancelled())
        {
            result.outcome = Callback::Outcome::cancelled;
            break;
        }
        const auto remaining = deadline - nowMs();
        if (remaining <= 0)
        {
            result.outcome = Callback::Outcome::timedOut;
            break;
        }
        const int ready = socket->waitUntilReady(true, (int) juce::jlimit(1.0, 50.0, remaining));
        if (ready < 0)
        {
            result.outcome = Callback::Outcome::failed;
            break;
        }
        if (ready == 0)
            continue;

        std::unique_ptr<juce::StreamingSocket> client(socket->waitForNextConnection());
        if (client == nullptr)
            continue;

        const auto head = readRequestHead(*client, cancel);
        const auto requestLine = head.upToFirstOccurrenceOf("\r\n", false, false);
        const auto tokens = juce::StringArray::fromTokens(requestLine, " ", "");
        if (tokens.size() != 3 || tokens[0] != "GET" || !tokens[2].startsWith("HTTP/1."))
        {
            ++rejected;
            respond(*client, 400, "Bad Request", "This request isn't a sign-in callback.");
            continue;
        }
        const auto target = tokens[1];
        if (target.upToFirstOccurrenceOf("?", false, false) != "/callback")
        {
            ++rejected;
            respond(*client, 404, "Not Found", "Nothing here.");
            continue;
        }

        juce::StringPairArray query;
        if (!parseQuery(target.fromFirstOccurrenceOf("?", false, false), query)
            || !pkce::constantTimeEquals(query["state"], expectedState))
        {
            ++rejected;
            respond(*client, 400, "Bad Request",
                    "This sign-in link doesn't match the sign-in Umbriel Bass started. Start again from the plugin.");
            continue;
        }

        result.toneId = query["tone_id"];
        if (query["error"].isNotEmpty())
        {
            result.outcome = Callback::Outcome::denied;
            result.error = query["error"].substring(0, 64).retainCharacters(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
            respond(*client, 200, "OK", "Sign-in didn't complete. You can close this tab and return to Umbriel Bass.");
        }
        else if (query["canceled"] == "true")
        {
            result.outcome = Callback::Outcome::canceledByUser;
            respond(*client, 200, "OK", "Canceled. You can close this tab and return to Umbriel Bass.");
        }
        else if (query["code"].isEmpty())
        {
            result.outcome = Callback::Outcome::denied;
            result.error = "missing_code";
            respond(*client, 400, "Bad Request", "The callback carried no authorization code. Start again from the plugin.");
        }
        else
        {
            result.outcome = Callback::Outcome::code;
            result.code = query["code"];
            respond(*client, 200, "OK", "Signed in to TONE3000. You can close this tab and return to Umbriel Bass.");
        }
        break;
    }

    close();
    return result;
}
} // namespace umbriel::net
