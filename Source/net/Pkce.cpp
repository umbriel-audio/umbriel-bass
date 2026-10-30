// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/Pkce.h"

#include <algorithm>

#include <juce_cryptography/juce_cryptography.h>

#if JUCE_WINDOWS
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <bcrypt.h>
    #if defined(_MSC_VER)
        #pragma comment(lib, "bcrypt.lib")
    #endif
#elif JUCE_MAC || JUCE_IOS || JUCE_BSD
    #include <stdlib.h>
#else
    #include <cerrno>
    #include <sys/random.h>
#endif

namespace umbriel::net::pkce
{
bool osSecureRandom(void* dest, size_t numBytes)
{
    if (numBytes == 0)
        return true;
#if JUCE_WINDOWS
    return BCryptGenRandom(nullptr, static_cast<PUCHAR>(dest), (ULONG) numBytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0;
#elif JUCE_MAC || JUCE_IOS || JUCE_BSD
    arc4random_buf(dest, numBytes);
    return true;
#else
    auto* bytes = static_cast<unsigned char*>(dest);
    size_t done = 0;
    while (done < numBytes)
    {
        const auto got = getrandom(bytes + done, numBytes - done, 0);
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            return false;
        }
        done += (size_t) got;
    }
    return true;
#endif
}

const char* osSecureRandomName()
{
#if JUCE_WINDOWS
    return "BCryptGenRandom";
#elif JUCE_MAC || JUCE_IOS || JUCE_BSD
    return "arc4random_buf";
#else
    return "getrandom";
#endif
}

juce::String base64Url(const void* data, size_t size)
{
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const auto* bytes = static_cast<const unsigned char*>(data);
    juce::String out;
    out.preallocateBytes(size * 4 / 3 + 4);
    size_t i = 0;
    for (; i + 3 <= size; i += 3)
    {
        const unsigned v = (unsigned) bytes[i] << 16 | (unsigned) bytes[i + 1] << 8 | bytes[i + 2];
        out << alphabet[(v >> 18) & 63] << alphabet[(v >> 12) & 63] << alphabet[(v >> 6) & 63] << alphabet[v & 63];
    }
    if (size - i == 1)
    {
        const unsigned v = (unsigned) bytes[i] << 16;
        out << alphabet[(v >> 18) & 63] << alphabet[(v >> 12) & 63];
    }
    else if (size - i == 2)
    {
        const unsigned v = (unsigned) bytes[i] << 16 | (unsigned) bytes[i + 1] << 8;
        out << alphabet[(v >> 18) & 63] << alphabet[(v >> 12) & 63] << alphabet[(v >> 6) & 63];
    }
    return out;
}

namespace
{
juce::String randomToken(RandomSource source)
{
    unsigned char bytes[32] = {};
    if (source == nullptr || !source(bytes, sizeof(bytes)))
        return {};
    auto text = base64Url(bytes, sizeof(bytes));
    juce::zeromem(bytes, sizeof(bytes));
    return text;
}
} // namespace

juce::String createVerifier(RandomSource source)
{
    return randomToken(source);
}

juce::String challengeFor(const juce::String& verifier)
{
    const auto utf8 = verifier.toRawUTF8();
    const auto digest = juce::SHA256(utf8, verifier.getNumBytesAsUTF8()).getRawData();
    return base64Url(digest.getData(), digest.getSize());
}

juce::String createState(RandomSource source)
{
    return randomToken(source);
}

bool isValidVerifier(const juce::String& verifier)
{
    return verifier.length() >= 43 && verifier.length() <= 128
           && verifier.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~");
}

bool constantTimeEquals(const juce::String& a, const juce::String& b)
{
    const auto x = a.toStdString();
    const auto y = b.toStdString();
    unsigned diff = (unsigned) (x.size() ^ y.size());
    const size_t n = std::max(x.size(), y.size());
    for (size_t i = 0; i < n; ++i)
    {
        const unsigned char cx = i < x.size() ? (unsigned char) x[i] : 0;
        const unsigned char cy = i < y.size() ? (unsigned char) y[i] : 0;
        diff |= (unsigned) (cx ^ cy);
    }
    return diff == 0 && !x.empty();
}
} // namespace umbriel::net::pkce
