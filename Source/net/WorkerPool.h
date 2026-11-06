// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <juce_core/juce_core.h>

namespace umbriel::net
{
// A fixed set of worker threads running queued jobs, for the TONE3000 service. Unlike juce::ThreadPool, stopping never
// kills a thread: juce::ThreadPool's destructor gives each idle worker 500 ms to exit and then calls TerminateThread
// on Windows. On a loaded machine a worker can still be finishing its last job's clean-up, or be inside its OS exit
// (thread-detach notifications, under the loader lock), after 500 ms; a thread killed there leaves that lock held, and
// every later thread start or exit in the host process then waits forever.
//
// stop() drops queued jobs, waits (bounded) for each worker to finish its current job, including destroying the job
// and what it captured, then joins them. A worker still busy at the bound is detached and left to finish on its own; it
// shares this pool's queue, so nothing it touches goes away under it.
class WorkerPool
{
public:
    WorkerPool(int numThreads, const juce::String& threadName) : state(std::make_shared<State>())
    {
        state->running = numThreads;
        for (int i = 0; i < numThreads; ++i)
            threads.emplace_back([s = state, threadName] { run(*s, threadName); });
    }

    ~WorkerPool() { stop(5000); }

    void add(std::function<void()> job)
    {
        {
            std::lock_guard lock(state->mutex);
            if (state->stopping)
                return;
            state->queue.push_back(std::move(job));
        }
        state->wake.notify_one();
    }

    // True when every worker has exited (joined); false when one was still busy after timeoutMs (< 0: no bound) and
    // the workers were left to finish on their own. Idempotent.
    bool stop(int timeoutMs)
    {
        if (stopped)
            return allJoined;
        stopped = true;
        std::deque<std::function<void()>> dropped;
        {
            std::lock_guard lock(state->mutex);
            state->stopping = true;
            dropped.swap(state->queue);
        }
        state->wake.notify_all();
        dropped.clear(); // their captures are destroyed here, on the stopping thread

        bool finished = true;
        {
            std::unique_lock lock(state->mutex);
            const auto done = [this] { return state->running == 0; };
            if (timeoutMs < 0)
                state->exited.wait(lock, done);
            else
                finished = state->exited.wait_for(lock, std::chrono::milliseconds(timeoutMs), done);
        }
        for (auto& t : threads)
        {
            if (!t.joinable())
                continue;
            if (finished)
                t.join(); // the worker has left its loop; this waits only for the OS to end the thread
            else
                t.detach();
        }
        threads.clear();
        allJoined = finished;
        return finished;
    }

private:
    struct State
    {
        std::mutex mutex;
        std::condition_variable wake, exited;
        std::deque<std::function<void()>> queue;
        bool stopping = false;
        int running = 0; // workers still inside their loop (mutex)
    };

    static void run(State& s, const juce::String& threadName)
    {
        juce::Thread::setCurrentThreadName(threadName);
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock lock(s.mutex);
                s.wake.wait(lock, [&s] { return s.stopping || !s.queue.empty(); });
                if (s.stopping)
                    break;
                job = std::move(s.queue.front());
                s.queue.pop_front();
            }
            try
            {
                job();
            }
            catch (...)
            {
                jassertfalse; // a job mustn't throw
            }
            job = nullptr; // destroy the job and its captures before this worker can count as idle
        }
        {
            std::lock_guard lock(s.mutex);
            --s.running;
        }
        s.exited.notify_all();
    }

    std::shared_ptr<State> state;
    std::vector<std::thread> threads;
    bool stopped = false, allJoined = false; // stop() is called from one thread (the owner's)

    JUCE_DECLARE_NON_COPYABLE(WorkerPool)
};
} // namespace umbriel::net
