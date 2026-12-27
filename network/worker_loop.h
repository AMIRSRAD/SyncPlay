#pragma once

#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include "../core/logging.h"

// One thread that runs tasks and timers in order. Network callbacks arrive on threads of the
// libraries; they only post here, so the code behind needs no locks and nothing is torn down
// inside a library's own callback.
//
// Tasks must hold their owner weakly. stop() drops what is waiting and, unless called from a
// task, returns when the running one is done; from a task, that task is the last. Sleeps when
// there is nothing to do.
class WorkerLoop {
public:
    using Clock = std::chrono::steady_clock;
    using Task = std::function<void()>;

    // Posting works from any thread, also after the loop is gone (then it does nothing), so
    // library callbacks can keep one of these instead of a pointer to the loop.
    class Handle {
    public:
        void post(Task task, std::chrono::milliseconds delay = std::chrono::milliseconds(0)) const {
            if (const auto core = m_core.lock())
                core->post(std::move(task), delay);
        }

    private:
        friend class WorkerLoop;
        struct Core {
            std::mutex mutex;
            std::condition_variable cv;
            std::multimap<Clock::time_point, Task> tasks; // equal times keep their order
            bool stopped = false;

            void post(Task task, std::chrono::milliseconds delay) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (stopped)
                        return;
                    // All immediate tasks share one key, so they can never overtake each other.
                    const auto when = delay.count() > 0 ? Clock::now() + delay : Clock::time_point{};
                    tasks.emplace(when, std::move(task));
                }
                cv.notify_one();
            }
        };
        std::weak_ptr<Core> m_core;
    };

    WorkerLoop() : m_core(std::make_shared<Core>()) {
        m_thread = std::thread([core = m_core] { run(*core); });
    }
    ~WorkerLoop() { stop(); }
    WorkerLoop(const WorkerLoop&) = delete;
    WorkerLoop& operator=(const WorkerLoop&) = delete;

    Handle handle() const {
        Handle out;
        out.m_core = m_core;
        return out;
    }
    void post(Task task, std::chrono::milliseconds delay = std::chrono::milliseconds(0)) {
        m_core->post(std::move(task), delay);
    }

    void stop() {
        std::multimap<Clock::time_point, Task> dropped; // destroyed outside the lock
        std::thread thread;
        {
            std::lock_guard<std::mutex> lock(m_core->mutex);
            m_core->stopped = true;
            dropped.swap(m_core->tasks);
            thread.swap(m_thread);
        }
        m_core->cv.notify_all();
        if (!thread.joinable())
            return;
        if (thread.get_id() == std::this_thread::get_id())
            thread.detach(); // the thread owns the core and ends after this task
        else
            thread.join();
    }

private:
    using Core = Handle::Core;

    static void run(Core& core) {
        std::unique_lock<std::mutex> lock(core.mutex);
        while (!core.stopped) {
            if (core.tasks.empty()) {
                core.cv.wait(lock);
                continue;
            }
            const auto first = core.tasks.begin();
            const auto when = first->first;
            if (when > Clock::now()) {
                core.cv.wait_until(lock, when);
                continue;
            }
            {
                Task task = std::move(first->second);
                core.tasks.erase(first);
                lock.unlock();
                try {
                    task();
                } catch (const std::exception& e) {
                    LogWarn("links") << "Task failed: " << e.what() << std::endl;
                }
            } // the task and what it holds are gone before the lock is taken again
            lock.lock();
        }
    }

    std::shared_ptr<Core> m_core;
    std::thread m_thread;
};
