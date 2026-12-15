#pragma once

#include "Pipeline.hpp"
#include <condition_variable>
#include <future>
#include <fstream>
#include <mutex>
#include <algorithm>
#include <deque>
#include <memory>
#include <thread>

namespace BSML::Images {
    // Task ownership stays on the main thread. A ticket identifies one native
    // request, even if the cache later asks for the same path again.
    class Worker {
    public:
        struct Ticket {};
        using Handle = std::shared_ptr<Ticket>;

    private:
        struct Job {
            std::packaged_task<Texture()> run;
            size_t size;
            Handle ticket;
            bool thumbnail;
        };
        std::mutex mutex;
        std::condition_variable ready;
        std::deque<Job> queue;
        size_t queuedBytes = 0;
        bool stopping = false;
        std::thread helper;
        std::thread thread{[this] { consume(false); }};

        // FIFO ensures older requests make progress. Only small first-frame
        // covers may also run on the helper, newest first during a backlog.
        void consume(bool thumbnailsOnly) {
            for (;;) {
                std::unique_lock lock(mutex);
                auto next = queue.end();
                ready.wait(lock, [&] {
                    if (stopping) return true;
                    next = queue.begin();
                    if (thumbnailsOnly) {
                        auto it = std::find_if(queue.rbegin(), queue.rend(), [](const Job& j) { return j.thumbnail; });
                        if (it == queue.rend()) return false;
                        next = std::prev(it.base());
                    }
                    return next != queue.end();
                });
                if (stopping) return;
                auto task = std::move(next->run);
                queuedBytes -= next->size;
                queue.erase(next);
                lock.unlock();
                task();
            }
        }

        template<class Work>
        std::future<Texture> enqueue(size_t size, Work work, Handle ticket = {}, bool thumbnail = false) {
            std::unique_lock lock(mutex);
            if (queue.size() >= 32 || size > 32 * 1024 * 1024 - queuedBytes) return {};
            if (thumbnail && !helper.joinable()) helper = std::thread([this] { consume(true); });
            std::packaged_task<Texture()> task(std::move(work));
            auto future = task.get_future();
            queue.push_back({std::move(task), size, std::move(ticket), thumbnail});
            queuedBytes += size;
            lock.unlock();
            ready.notify_all();
            return future;
        }

    public:
        // A running decode finishes normally. Its result will never be uploaded.
        bool cancel(const Handle& ticket) {
            if (!ticket) return false;
            std::lock_guard lock(mutex);
            auto it = std::find_if(queue.begin(), queue.end(), [&](const Job& j) { return j.ticket == ticket; });
            if (it == queue.end()) return false;
            queuedBytes -= it->size;
            queue.erase(it);
            return true;
        }

        ~Worker() {
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            ready.notify_all();
            if (helper.joinable()) helper.join();
            thread.join();
        }

        std::future<Texture> submit(std::span<const uint8_t> data, Options opt) {
            if (data.empty() || data.size() > 32 * 1024 * 1024) return {};
            return enqueue(data.size(), [bytes = std::vector<uint8_t>(data.begin(), data.end()), opt] {
                return Decode(bytes, opt);
            });
        }

        std::future<Texture> submitFile(std::string path, Options opt, Handle ticket = {}) {
            return enqueue(0, [path = std::move(path), opt] {
                std::ifstream file(path, std::ios::binary | std::ios::ate);
                auto size = file.tellg();
                if (size <= 0 || size > 32 * 1024 * 1024)
                    throw std::runtime_error("missing, empty or oversized image");
                std::vector<uint8_t> bytes(static_cast<size_t>(size));
                if (!file.seekg(0).read(reinterpret_cast<char*>(bytes.data()), size))
                    throw std::runtime_error("image read failed");
                return Decode(bytes, opt);
            }, std::move(ticket), opt.firstFrameOnly && opt.width <= 256 && opt.height <= 256);
        }
    };
}
