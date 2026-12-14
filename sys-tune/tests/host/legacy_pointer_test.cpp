#include <atomic>
#include <barrier>
#include <cstdio>
#include <memory>
#include <thread>

// Controlled handoff at the second load in the legacy GetCurrentQueueItem.
// Atomic loads make the host model deterministic without invoking C++ UB.
struct Source {
    unsigned Tell() const { return 640; }
};

int main() {
    auto owned = std::make_unique<Source>();
    std::atomic<Source*> published{owned.get()};
    std::barrier told{2}, retired{2};
    std::thread audio([&] {
        told.arrive_and_wait();
        published = nullptr;
        owned.reset();
        retired.arrive_and_wait();
    });
    const unsigned frame = published.load()->Tell();
    told.arrive_and_wait();
    retired.arrive_and_wait();
    const bool missing = published.load() == nullptr;
    audio.join();
    if (missing && frame == 640) {
        std::puts("legacy poll 32: source retired after Tell and before GetSampleRate");
        return 1;
    }
    return 0;
}
