// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "net/SecureStore.h"

#if JUCE_WINDOWS
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <wincred.h>
    #if defined(_MSC_VER)
        #pragma comment(lib, "advapi32.lib")
    #endif
#elif !(JUCE_MAC || JUCE_IOS)
    #include <cstdio>
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace umbriel::net
{
SecureStore::SecureStore(const juce::String& targetName, const juce::File& fallbackFolder)
    : target(targetName), folder(fallbackFolder)
{
}

juce::File SecureStore::defaultFallbackFolder()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Umbriel Audio")
        .getChildFile("Umbriel Bass")
        .getChildFile("credentials");
}

#if JUCE_WINDOWS
namespace
{
constexpr int partBytes = 2048; // under CRED_MAX_CREDENTIAL_BLOB_SIZE (2560) for a local-machine credential

juce::String partName(const juce::String& target, int index) { return target + "#" + juce::String(index); }

bool writeCredential(const juce::String& name, const void* data, size_t size)
{
    CREDENTIALW credential {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(name.toWideCharPointer());
    credential.CredentialBlobSize = (DWORD) size;
    credential.CredentialBlob = static_cast<LPBYTE>(const_cast<void*>(data));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<LPWSTR>(L"Umbriel Bass");
    return CredWriteW(&credential, 0) != FALSE;
}

bool readCredential(const juce::String& name, juce::MemoryBlock& out)
{
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(name.toWideCharPointer(), CRED_TYPE_GENERIC, 0, &credential))
        return false;
    out.replaceAll(credential->CredentialBlob, credential->CredentialBlobSize);
    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    CredFree(credential);
    return true;
}

bool deleteCredential(const juce::String& name)
{
    return CredDeleteW(name.toWideCharPointer(), CRED_TYPE_GENERIC, 0) != FALSE || GetLastError() == ERROR_NOT_FOUND;
}

int storedPartCount(const juce::String& target)
{
    juce::MemoryBlock header;
    if (!readCredential(target, header))
        return 0;
    const auto text = header.toString();
    return text.startsWith("parts:") ? juce::jlimit(0, 64, text.fromFirstOccurrenceOf(":", false, false).getIntValue())
                                     : 0;
}
} // namespace

const char* SecureStore::backendName() { return "Windows Credential Manager"; }
bool SecureStore::isPersistent() const { return true; }
juce::File SecureStore::fallbackFile() const { return {}; }

bool SecureStore::save(const juce::String& secret)
{
    std::lock_guard lock(mutex);
    const int oldParts = storedPartCount(target);
    const auto utf8 = secret.toRawUTF8();
    const auto size = secret.getNumBytesAsUTF8();
    const int parts = juce::jmax(1, (int) ((size + partBytes - 1) / partBytes));
    if (parts > 64)
        return false;
    for (int i = 0; i < parts; ++i)
    {
        const size_t offset = (size_t) i * partBytes;
        if (!writeCredential(partName(target, i), utf8 + offset, juce::jmin((size_t) partBytes, size - offset)))
            return false;
    }
    for (int i = parts; i < oldParts; ++i)
        deleteCredential(partName(target, i));
    const auto header = "parts:" + juce::String(parts);
    return writeCredential(target, header.toRawUTF8(), header.getNumBytesAsUTF8());
}

juce::String SecureStore::load()
{
    std::lock_guard lock(mutex);
    const int parts = storedPartCount(target);
    juce::MemoryBlock all;
    for (int i = 0; i < parts; ++i)
    {
        juce::MemoryBlock part;
        if (!readCredential(partName(target, i), part))
            return {};
        all.append(part.getData(), part.getSize());
        part.fillWith(0);
    }
    auto text = all.toString();
    all.fillWith(0);
    return text;
}

bool SecureStore::remove()
{
    std::lock_guard lock(mutex);
    const int parts = juce::jmax(storedPartCount(target), 1);
    bool ok = deleteCredential(target);
    for (int i = 0; i < parts; ++i)
        ok = deleteCredential(partName(target, i)) && ok;
    return ok;
}

#elif JUCE_MAC || JUCE_IOS

// Keychain support comes later; until then nothing persists and the service keeps tokens in memory.
const char* SecureStore::backendName() { return "unavailable (macOS Keychain not implemented yet)"; }
bool SecureStore::isPersistent() const { return false; }
juce::File SecureStore::fallbackFile() const { return {}; }
bool SecureStore::save(const juce::String&)
{
    juce::ignoreUnused(folder);
    return false;
}
juce::String SecureStore::load() { return {}; }
bool SecureStore::remove() { return true; }

#else

const char* SecureStore::backendName() { return "owner-only file (0600)"; }
bool SecureStore::isPersistent() const { return true; }

juce::File SecureStore::fallbackFile() const
{
    juce::String name;
    for (auto c : target)
        name << (juce::CharacterFunctions::isLetterOrDigit(c) ? juce::String::charToString(c) : juce::String("_"));
    return folder.getChildFile(name + ".token");
}

bool SecureStore::save(const juce::String& secret)
{
    std::lock_guard lock(mutex);
    if (!folder.createDirectory() && !folder.isDirectory()) // another process may create it first
        return false;
    ::chmod(folder.getFullPathName().toRawUTF8(), 0700);
    const auto file = fallbackFile();
    const auto temp = file.getSiblingFile(file.getFileName() + "." + juce::Uuid().toString() + ".tmp");
    const int fd = ::open(temp.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    ::fchmod(fd, 0600);
    const auto utf8 = secret.toRawUTF8();
    size_t size = secret.getNumBytesAsUTF8(), done = 0;
    bool ok = true;
    while (done < size)
    {
        const auto wrote = ::write(fd, utf8 + done, size - done);
        if (wrote <= 0)
        {
            ok = false;
            break;
        }
        done += (size_t) wrote;
    }
    ok = (::fsync(fd) == 0) && ok;
    ok = (::close(fd) == 0) && ok;
    if (!ok || ::rename(temp.getFullPathName().toRawUTF8(), file.getFullPathName().toRawUTF8()) != 0)
    {
        ::unlink(temp.getFullPathName().toRawUTF8());
        return false;
    }
    return true;
}

juce::String SecureStore::load()
{
    std::lock_guard lock(mutex);
    const auto path = fallbackFile().getFullPathName();
    struct stat info {};
    if (::lstat(path.toRawUTF8(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != ::getuid()
        || (info.st_mode & 077) != 0 || info.st_size > 64 * 1024)
        return {};
    return fallbackFile().loadFileAsString();
}

bool SecureStore::remove()
{
    std::lock_guard lock(mutex);
    const auto file = fallbackFile();
    return !file.exists() || file.deleteFile();
}

#endif
} // namespace umbriel::net
