#pragma once

#include "Pipeline.hpp"
#include <condition_variable>
#include <future>
#include <mutex>
#include <queue>
#include <thread>

namespace BSML::Images {
    // A single native consumer bounds peak decode memory. Only the main thread
    // owns managed state and callbacks. The future contains native pixels only.
    class Worker {
        std::mutex mutex;
        std::condition_variable ready;
        std::queue<std::packaged_task<Texture()>> queue;
        size_t queuedBytes = 0;
        bool stopping = false;
        std::thread thread{[this] {
            for (;;) {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&] { return stopping || !queue.empty(); });
                if (stopping) return;
                auto task = std::move(queue.front());
                queue.pop();
                lock.unlock();
                task();
            }
        }};

    public:
        ~Worker() {
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            ready.notify_one();
            thread.join();
        }

        std::future<Texture> submit(std::span<const uint8_t> data, Options opt) {
            std::unique_lock lock(mutex);
            if (queue.size() >= 16 || data.empty() || data.size() > 32 * 1024 * 1024 - queuedBytes)
                return {};
            auto& task = queue.emplace([this, bytes = std::vector<uint8_t>(data.begin(), data.end()), opt] {
                {
                    std::lock_guard lock(mutex);
                    queuedBytes -= bytes.size();
                }
                return Decode(bytes, opt);
            });
            queuedBytes += data.size();
            auto future = task.get_future();
            lock.unlock();
            ready.notify_one();
            return future;
        }
    };
}
