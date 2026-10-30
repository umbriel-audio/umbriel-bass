// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "net/Transport.h"

// Where the TONE3000 service may send a request (and the user's Bearer token): HTTPS to tone3000.com or one of its
// subdomains (the API at www.tone3000.com/api/v1 and model downloads), on the default port, nothing else. Redirects
// are followed by hand, at most a few hops, and each hop must pass the same check, so a token can never follow a
// redirect to a storage CDN or anywhere else. If TONE3000 confirms model_url resolves to another host, add it here.
namespace umbriel::net
{
struct ParsedUrl
{
    juce::String scheme, host, pathAndQuery;
    int port = -1; // -1 = default
    bool valid = false;
};

// A strict parser for the URLs we send to: scheme://host[:port][/path][?query]; anything unusual (user info,
// backslashes, percent-encoding or odd characters in the host, whitespace or control characters) is invalid.
ParsedUrl parseUrl(const juce::String& url);

// True for "tone3000.com" and "<label>.tone3000.com" (lowercase, as parseUrl returns it).
bool isAllowedHost(const juce::String& host);

// Empty when the request may go to `url`; otherwise a readable reason (never echoes a query string).
juce::String checkUrl(const juce::String& url);

// A Location header resolved against the URL that returned it ("" if it can't be resolved).
juce::String resolveLocation(const juce::String& baseUrl, const juce::String& location);

// The URL without its query and fragment, for logs and messages: queries can carry codes and states.
juce::String withoutQuery(const juce::String& url);

struct PolicyResult
{
    HttpResponse response;
    juce::String refusal; // non-empty when the allow-list stopped the request (nothing was sent to that URL)
    juce::String finalUrl;
};

// Sends through `transport`, checking the allow-list before the first request and every redirect hop. GET only
// follows redirects (a POST redirect is refused). Headers, including Authorization, are re-sent only to hops that
// pass the check, i.e. never off the list.
PolicyResult sendWithPolicy(Transport& transport, HttpRequest request, const CancelToken& cancel,
                            const BodySink& sink = {}, const ProgressFn& progress = {}, int maxRedirects = 5);
} // namespace umbriel::net
