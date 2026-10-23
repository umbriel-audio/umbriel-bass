// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "AllocationTracker.h"

#include <atomic>
#include <cstdlib>
#include <new>

#if UMBRIEL_RTSAN
    #if !defined(__has_feature) || !__has_feature(realtime_sanitizer)
        #error "UMBRIEL_RTSAN needs clang's -fsanitize=realtime"
    #endif
// The runtime's entry points for a real-time context (what [[clang::nonblocking]] functions call); not in the public header.
extern "C" void __rtsan_realtime_enter();
extern "C" void __rtsan_realtime_exit();
#endif

namespace
{
thread_local bool tracking = false;
thread_local bool inRealtimeContext = false;
std::atomic<int> count { 0 };

inline void record()
{
    if (tracking)
        count.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

#if defined(_MSC_VER) && defined(_DEBUG)

    #include <crtdbg.h>

namespace
{
int crtAllocHook(int allocType, void*, size_t, int blockType, long, const unsigned char*, int)
{
    // _CRT_BLOCK is the CRT's own internal bookkeeping; everything else is a real heap operation.
    if (blockType != _CRT_BLOCK
        && (allocType == _HOOK_ALLOC || allocType == _HOOK_REALLOC || allocType == _HOOK_FREE))
        record();
    return 1; // allow the operation
}

const bool hookInstalled = []
{
    _CrtSetAllocHook(crtAllocHook);
    return true;
}();
} // namespace

bool alloc_tracker::coversMalloc() { return hookInstalled; }

#else

namespace
{
void* allocate(std::size_t size)
{
    record();
    return std::malloc(size != 0 ? size : 1);
}

void* allocateAligned(std::size_t size, std::align_val_t alignment)
{
    record();
    #ifdef _WIN32
    return _aligned_malloc(size != 0 ? size : 1, static_cast<std::size_t>(alignment));
    #else
    const auto align = static_cast<std::size_t>(alignment);
    return std::aligned_alloc(align, ((size != 0 ? size : 1) + align - 1) / align * align);
    #endif
}

void release(void* ptr) noexcept
{
    if (ptr != nullptr)
        record();
    std::free(ptr);
}

void releaseAligned(void* ptr) noexcept
{
    if (ptr != nullptr)
        record();
    #ifdef _WIN32
    _aligned_free(ptr);
    #else
    std::free(ptr);
    #endif
}

template <typename Fn>
void* orThrow(Fn&& fn)
{
    if (void* ptr = fn())
        return ptr;
    throw std::bad_alloc();
}
} // namespace

void* operator new(std::size_t n) { return orThrow([n] { return allocate(n); }); }
void* operator new[](std::size_t n) { return orThrow([n] { return allocate(n); }); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return allocate(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return allocate(n); }
void* operator new(std::size_t n, std::align_val_t a) { return orThrow([n, a] { return allocateAligned(n, a); }); }
void* operator new[](std::size_t n, std::align_val_t a) { return orThrow([n, a] { return allocateAligned(n, a); }); }
void* operator new(std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocateAligned(n, a); }
void* operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocateAligned(n, a); }

void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, std::size_t) noexcept { release(p); }
void operator delete[](void* p, std::size_t) noexcept { release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete(void* p, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete[](void* p, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { releaseAligned(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { releaseAligned(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { releaseAligned(p); }

bool alloc_tracker::coversMalloc() { return false; }

#endif

void alloc_tracker::begin(bool realtime)
{
    count.store(0);
    tracking = true;
    inRealtimeContext = realtime;
#if UMBRIEL_RTSAN
    if (realtime)
        __rtsan_realtime_enter();
#endif
}

int alloc_tracker::end()
{
#if UMBRIEL_RTSAN
    if (inRealtimeContext)
        __rtsan_realtime_exit();
#endif
    inRealtimeContext = false;
    tracking = false;
    return count.load();
}
