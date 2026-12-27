#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "logging.h"

// Runs jobs one after the other on a thread of its own, for work that may wait for the disk.
// Destroying it drops what has not begun and does not wait: a dead network drive must not
// freeze the app, so jobs own what they use.
class SerialWorker {
public:
    SerialWorker() : m(std::make_shared<Shared>()) {}
    ~SerialWorker() {
        std::lock_guard lock(m->mutex);
        m->stop = true;
        m->wake.notify_all();
    }
    SerialWorker(const SerialWorker&) = delete;
    SerialWorker& operator=(const SerialWorker&) = delete;

    void post(std::function<void()> job) {
        std::lock_guard lock(m->mutex);
        m->jobs.push_back(std::move(job));
        if (!m->running) {
            m->running = true;
            std::thread(run, m).detach();
        }
        m->wake.notify_all();
    }

    // False when it took too long.
    bool waitIdle(std::chrono::milliseconds most) {
        std::unique_lock lock(m->mutex);
        return m->idle.wait_for(lock, most, [&] { return m->jobs.empty() && !m->busy; });
    }

    size_t waiting() const {
        std::lock_guard lock(m->mutex);
        return m->jobs.size();
    }

private:
    struct Shared {
        std::mutex mutex;
        std::condition_variable wake, idle;
        std::deque<std::function<void()>> jobs;
        bool running = false;
        bool busy = false;
        bool stop = false;
    };

    static void run(std::shared_ptr<Shared> self) {
        std::unique_lock lock(self->mutex);
        for (;;) {
            // The thread goes away after a while without work.
            self->wake.wait_for(lock, std::chrono::seconds(10),
                                [&] { return self->stop || !self->jobs.empty(); });
            if (self->jobs.empty() || self->stop)
                break;
            const auto job = std::move(self->jobs.front());
            self->jobs.pop_front();
            self->busy = true;
            lock.unlock();
            try {
                job();
            } catch (const std::exception& e) {
                LogWarn("worker") << "Job failed: " << e.what() << std::endl;
            }
            lock.lock();
            self->busy = false;
            self->idle.notify_all();
        }
        self->running = false;
        self->jobs.clear();
    }

    std::shared_ptr<Shared> m;
};
