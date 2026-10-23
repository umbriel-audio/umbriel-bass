// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace engine
{
// Fixed-capacity, lock-free single-producer/single-consumer queue of pointers. The audio thread pushes instances
// it has finished with; the message thread pops and deletes them. push() never allocates, frees or blocks, and
// fails when the queue is full (the caller keeps the pointer and retries).
template <typename T, size_t Capacity>
class RetireQueue
{
public:
    static constexpr size_t capacity = Capacity;

    // Producer (audio thread).
    bool push(T* item) noexcept
    {
        const size_t w = writeIndex.load(std::memory_order_relaxed);
        if (w - readIndex.load(std::memory_order_acquire) == Capacity)
            return false;
        items[w % Capacity] = item;
        writeIndex.store(w + 1, std::memory_order_release);
        return true;
    }

    // Consumer (message thread). Returns nullptr when empty.
    T* pop() noexcept
    {
        const size_t r = readIndex.load(std::memory_order_relaxed);
        if (r == writeIndex.load(std::memory_order_acquire))
            return nullptr;
        T* item = items[r % Capacity];
        readIndex.store(r + 1, std::memory_order_release);
        return item;
    }

    size_t size() const noexcept
    {
        return writeIndex.load(std::memory_order_acquire) - readIndex.load(std::memory_order_acquire);
    }

private:
    std::array<T*, Capacity> items {};
    std::atomic<size_t> writeIndex { 0 }, readIndex { 0 };
};
} // namespace engine
