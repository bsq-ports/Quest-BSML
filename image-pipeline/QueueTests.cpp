#include "Worker.hpp"
#include <atomic>
#include <stdexcept>

using namespace BSML::Images;

// Hold both consumers inside a stand-in decoder so ordering and saturation
// checks never depend on how fast the machine can read a fixture.
static std::promise<void> entered[2], resume[2];
static std::atomic<int> calls;

Texture BSML::Images::Decode(std::span<const uint8_t>, Options opt) {
    int index = calls++;
    if (index < 2) {
        entered[index].set_value();
        resume[index].get_future().wait();
    }
    return Texture{opt.width, opt.height};
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    Worker worker;
    Options opt{256, 256, true, true, true, true};
    auto first = worker.submitFile(argv[1], opt);
    entered[0].get_future().wait();
    auto second = worker.submitFile(argv[1], opt);
    entered[1].get_future().wait();
    auto ticket = std::make_shared<Worker::Ticket>();
    auto stale = worker.submitFile(argv[1], opt, ticket);
    std::vector<std::future<Texture>> pending;
    for (int i = 0; i < 31; ++i) pending.push_back(worker.submitFile(argv[1], opt));
    bool full = !worker.submitFile(argv[1], opt).valid();
    bool removed = worker.cancel(ticket) && !worker.cancel(ticket);
    auto replacement = worker.submitFile(argv[1], opt);
    for (auto& gate : resume) gate.set_value();
    if (!full || !removed || !replacement.valid()) return 3;
    try {
        stale.get();
        return 4;
    } catch (const std::future_error& e) {
        if (e.code() != std::future_errc::broken_promise) return 5;
    }
    first.get();
    second.get();
    replacement.get();
    for (auto& result : pending) result.get();
    return calls == 34 ? 0 : 6;
}
