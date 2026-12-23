#pragma once

#include <deque>
#include <exception>
#include <functional>
#include <mutex>

#include "logging.h"

class TaskQueue {
public:
    void push(std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(std::move(fn));
    }

    void drain() {
        std::deque<std::function<void()>> work;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            work.swap(m_queue);
        }
        for (auto& fn : work) {
            // One failing task must not take the rest, or the app, with it.
            try {
                if (fn)
                    fn();
            } catch (const std::exception& e) {
                LogWarn("tasks") << "Task failed: " << e.what() << std::endl;
            }
        }
    }

    void clear() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.clear();
    }

private:
    std::deque<std::function<void()>> m_queue;
    std::mutex m_mutex;
};
