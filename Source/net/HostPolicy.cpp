// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/HostPolicy.h"

namespace umbriel::net
{
namespace
{
constexpr const char* allowedDomain = "tone3000.com";

bool isHostChar(juce::juce_wchar c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
}
} // namespace

ParsedUrl parseUrl(const juce::String& url)
{
    ParsedUrl parsed;
    for (auto c : url)
        if (c <= 0x20 || c == 0x7f || c == '\\')
            return parsed;

    const int schemeEnd = url.indexOf("://");
    if (schemeEnd <= 0)
        return parsed;
    parsed.scheme = url.substring(0, schemeEnd).toLowerCase();

    const auto rest = url.substring(schemeEnd + 3);
    int authorityEnd = rest.length();
    for (int i = 0; i < rest.length(); ++i)
        if (rest[i] == '/' || rest[i] == '?' || rest[i] == '#')
        {
            authorityEnd = i;
            break;
        }
    const auto authority = rest.substring(0, authorityEnd);
    parsed.pathAndQuery = rest.substring(authorityEnd);
    if (authority.isEmpty() || authority.containsAnyOf("@%[]"))
        return parsed;

    auto host = authority;
    if (authority.containsChar(':'))
    {
        host = authority.upToFirstOccurrenceOf(":", false, false);
        const auto portText = authority.fromFirstOccurrenceOf(":", false, false);
        if (portText.isEmpty() || portText.length() > 5 || !portText.containsOnly("0123456789"))
            return parsed;
        parsed.port = portText.getIntValue();
    }
    host = host.toLowerCase();
    if (host.isEmpty() || host.startsWithChar('.') || host.endsWithChar('.') || host.contains(".."))
        return parsed;
    for (auto c : host)
        if (!isHostChar(c))
            return parsed;

    parsed.host = host;
    parsed.valid = true;
    return parsed;
}

bool isAllowedHost(const juce::String& host)
{
    const juce::String domain(allowedDomain);
    if (host == domain)
        return true;
    if (!host.endsWith("." + domain))
        return false;
    const auto label = host.dropLastCharacters(domain.length() + 1);
    return label.isNotEmpty() && !label.startsWithChar('-');
}

juce::String checkUrl(const juce::String& url)
{
    const auto parsed = parseUrl(url);
    if (!parsed.valid)
        return "refused a malformed address";
    if (parsed.scheme != "https")
        return "refused a non-HTTPS address (" + parsed.scheme + "://" + parsed.host + ")";
    if (parsed.port != -1 && parsed.port != 443)
        return "refused a non-standard port on " + parsed.host;
    if (!isAllowedHost(parsed.host))
        return "refused a host outside TONE3000 (" + parsed.host + ")";
    return {};
}

juce::String resolveLocation(const juce::String& baseUrl, const juce::String& location)
{
    const auto loc = location.trim();
    if (loc.isEmpty())
        return {};
    if (loc.contains("://"))
        return loc;
    const auto base = parseUrl(baseUrl);
    if (!base.valid)
        return {};
    const auto origin = base.scheme + "://" + base.host + (base.port != -1 ? ":" + juce::String(base.port) : "");
    if (loc.startsWith("//"))
        return base.scheme + ":" + loc;
    if (loc.startsWithChar('/'))
        return origin + loc;
    auto path = base.pathAndQuery.upToFirstOccurrenceOf("?", false, false).upToFirstOccurrenceOf("#", false, false);
    path = path.upToLastOccurrenceOf("/", true, false);
    if (path.isEmpty())
        path = "/";
    return origin + path + loc;
}

juce::String withoutQuery(const juce::String& url)
{
    return url.upToFirstOccurrenceOf("?", false, false).upToFirstOccurrenceOf("#", false, false);
}

PolicyResult sendWithPolicy(Transport& transport, HttpRequest request, const CancelToken& cancel, const BodySink& sink,
                            const ProgressFn& progress, int maxRedirects)
{
    PolicyResult result;
    for (int hop = 0;; ++hop)
    {
        result.finalUrl = request.url;
        if (const auto refusal = checkUrl(request.url); refusal.isNotEmpty())
        {
            result.refusal = refusal;
            result.response = {};
            return result;
        }

        result.response = transport.perform(request, cancel, sink, progress);
        const auto status = result.response.status;
        const bool isRedirect = result.response.arrived()
                                && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308);
        if (!isRedirect)
            return result;

        if (!request.method.equalsIgnoreCase("GET"))
        {
            result.refusal = "refused a redirect of a POST request";
            return result;
        }
        if (hop >= maxRedirects)
        {
            result.refusal = "refused: too many redirects";
            return result;
        }
        const auto next = resolveLocation(request.url, result.response.header("Location"));
        if (next.isEmpty())
        {
            result.refusal = "refused a redirect without a usable Location";
            return result;
        }
        if (const auto refusal = checkUrl(next); refusal.isNotEmpty())
        {
            result.refusal = "redirect " + refusal;
            return result;
        }
        request.url = next;
    }
}
} // namespace umbriel::net
