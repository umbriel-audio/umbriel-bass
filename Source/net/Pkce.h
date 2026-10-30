// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <juce_core/juce_core.h>

// OAuth 2.0 PKCE (RFC 7636, S256) and the `state` value, from the operating system's CSPRNG: BCryptGenRandom on
// Windows, arc4random_buf on macOS, getrandom() on Linux. Never juce::Random, which is predictable (TONE3000's own
// examples use it; we don't).
namespace umbriel::net::pkce
{
// Fills `dest` with cryptographically secure random bytes; false if the OS source failed (then nothing may be used).
using RandomSource = bool (*)(void* dest, size_t numBytes);
bool osSecureRandom(void* dest, size_t numBytes);
const char* osSecureRandomName();

// Base64url without padding (RFC 4648 §5), as PKCE and our state use.
juce::String base64Url(const void* data, size_t size);

// 32 random bytes -> a 43-character verifier from the unreserved set. Empty if the random source failed.
juce::String createVerifier(RandomSource source = osSecureRandom);
// base64url(SHA-256(ASCII(verifier))).
juce::String challengeFor(const juce::String& verifier);
// 32 random bytes, base64url: the anti-CSRF `state`. Empty if the random source failed.
juce::String createState(RandomSource source = osSecureRandom);

// 43..128 characters from [A-Za-z0-9-._~] (RFC 7636 §4.1).
bool isValidVerifier(const juce::String& verifier);
// Compares without an early exit, so timing doesn't reveal how much of a state matched.
bool constantTimeEquals(const juce::String& a, const juce::String& b);
} // namespace umbriel::net::pkce
