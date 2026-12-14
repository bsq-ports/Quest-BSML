#pragma once

#include "Pipeline.hpp"
#include <condition_variable>
#include <future>
#include <fstream>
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

        // Both submission paths use the same queue. The worker never receives a
        // managed string, task or cancellation token.
        template<class Work>
        std::future<Texture> enqueue(size_t size, Work work) {
            std::unique_lock lock(mutex);
            if (queue.size() >= 32 || size > 32 * 1024 * 1024 - queuedBytes) return {};
            auto& task = queue.emplace([this, size, work = std::move(work)] {
                {
                    std::lock_guard lock(mutex);
                    queuedBytes -= size;
                }
                return work();
            });
            queuedBytes += size;
            auto future = task.get_future();
            lock.unlock();
            ready.notify_one();
            return future;
        }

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
            if (data.empty() || data.size() > 32 * 1024 * 1024) return {};
            return enqueue(data.size(), [bytes = std::vector<uint8_t>(data.begin(), data.end()), opt] {
                return Decode(bytes, opt);
            });
        }

        std::future<Texture> submitFile(std::string path, Options opt) {
            return enqueue(0, [path = std::move(path), opt] {
                std::ifstream file(path, std::ios::binary | std::ios::ate);
                auto size = file.tellg();
                if (size <= 0 || size > 32 * 1024 * 1024)
                    throw std::runtime_error("missing, empty or oversized image");
                std::vector<uint8_t> bytes(static_cast<size_t>(size));
                if (!file.seekg(0).read(reinterpret_cast<char*>(bytes.data()), size))
                    throw std::runtime_error("image read failed");
                return Decode(bytes, opt);
            });
        }
    };
}
