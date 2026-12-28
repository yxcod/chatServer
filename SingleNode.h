#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace single_node {
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable:4996)
#endif
inline unsigned setting(const char* name, unsigned fallback, unsigned ceiling) {
    const char* value = std::getenv(name);
    if (!value || !*value) return fallback;
    char* end = nullptr;
    const auto n = std::strtoul(value, &end, 10);
    return !*end && n && n <= ceiling ? static_cast<unsigned>(n) : fallback;
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif

struct Counters {
    std::atomic<unsigned long long> pings{0}, expired{0}, dbTimeouts{0}, slowDbWaits{0},
        slowClients{0}, busy{0}, presenceRetries{0}, planBatches{0}, giftBatches{0};
};
inline Counters stats;

// One FIFO per stripe: a hot conversation cannot consume all workers. Limit
// both item count and retained payload. No caller-runs fallback on IO threads.
class Workers {
    using Clock = std::chrono::steady_clock;
    struct Job {
        std::function<void()> run;
        size_t bytes;
        Clock::time_point enqueued;
    };
    struct Lane {
        std::mutex lock;
        std::condition_variable ready;
        std::deque<Job> queue;
        size_t bytes = 0;
        bool closing = false;
        std::thread worker;
        ~Lane() {
            {
                std::lock_guard<std::mutex> guard(lock);
                closing = true;
            }
            ready.notify_one();
            if (worker.joinable()) worker.join();
        }
    };
    const size_t countLimit, byteLimit;
    void serve(Lane& lane) {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> guard(lane.lock);
                lane.ready.wait(guard, [&]{return lane.closing || !lane.queue.empty();});
                if (lane.queue.empty()) return;
                job = std::move(lane.queue.front());
                lane.queue.pop_front();
                lane.bytes -= job.bytes;
            }
            try { job.run(); }
            catch (...) { ++failed; }
            if (Clock::now() - job.enqueued > std::chrono::milliseconds(250)) ++slow;
            ++completed;
            --pending;
        }
    }
public:
    std::atomic<unsigned long long> completed{0}, rejected{0}, failed{0}, slow{0}, pending{0};
    explicit Workers(unsigned n, size_t count = 256, size_t bytes = 4u << 20)
        : countLimit(count), byteLimit(bytes) {
        for (unsigned i=0; i<n; ++i) {
            lanes.emplace_back(std::make_unique<Lane>());
            auto* lane = lanes.back().get();
            lane->worker = std::thread([this,lane]{serve(*lane);});
        }
    }
    bool post(size_t key, size_t bytes, std::function<void()> job) {
        auto& lane = *lanes[key % lanes.size()];
        {
            std::lock_guard<std::mutex> guard(lane.lock);
            if (lane.closing || lane.queue.size() >= countLimit || bytes > byteLimit - lane.bytes) {
                ++rejected;
                return false;
            }
            lane.queue.push_back({std::move(job),bytes,Clock::now()});
            lane.bytes += bytes;
            ++pending;
        }
        lane.ready.notify_one();
        return true;
    }
private:
    // Destroy and join the lanes before destroying counters used by serve().
    std::vector<std::unique_ptr<Lane>> lanes;
};

inline Workers& chat() {
    static Workers workers(setting("CHATSERVER_CHAT_WORKERS",4,32));
    return workers;
}
inline Workers& reads() {
    static Workers workers(setting("CHATSERVER_READ_WORKERS",2,16),128);
    return workers;
}

// Protect chat fan-out if a stalled client stops renewing its application
// heartbeat. This bounds offered bytes, not the native TCP write buffer.
struct PeerBudget {
    std::atomic<unsigned> queued{0};
    std::atomic<size_t> bytes{0};
    static constexpr size_t limit = 8u << 20;
    bool offer(size_t size) {
        auto used = bytes.load();
        do {
            if (size > limit - used) return false;
        } while (!bytes.compare_exchange_weak(used, used + size));
        return true;
    }
    void renew() { bytes = 0; }
};
}
