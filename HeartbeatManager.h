#pragma once
#include <chrono>
#include <iterator>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

// Serialized with onlineUsers by connMutex. No database work under that lock.
// All leases have the same lifetime, so renewal moves a node to the tail in O(1).
class HeartbeatManager {
public:
    using Clock = std::chrono::steady_clock;
    using Changes = std::unordered_map<std::string,bool>;
    static HeartbeatManager& GetInstance();
    void connected(const std::string& user, Clock::time_point now = Clock::now()) {
        if (renew(user,now)) return;
        order.push_back({user,now});
        active.emplace(user,std::prev(order.end()));
        dirty[user] = true;
    }
    bool renew(const std::string& user, Clock::time_point now = Clock::now()) {
        auto found = active.find(user);
        if (found == active.end()) return false;
        found->second->seen = now;
        order.splice(order.end(), order, found->second);
        return true;
    }
    void disconnected(const std::string& user) {
        const auto it = active.find(user);
        if (it == active.end()) return;
        order.erase(it->second);
        active.erase(it);
        dirty[user] = false;
    }
    std::string oldestExpired(Clock::time_point now = Clock::now()) const {
        if (order.empty() || now-order.front().seen <= std::chrono::seconds(30)) return {};
        return order.front().user;
    }
    Changes takeChanges(size_t limit) {
        Changes batch;
        while (batch.size()<limit && !dirty.empty()) batch.insert(dirty.extract(dirty.begin()));
        return batch;
    }
    void retry(Changes& failed) {
        // A reconnect during a failed write must win over the old offline job.
        dirty.merge(failed);
    }
    static void checkHeartbeatTimeout();
    static void flush();
private:
    struct Entry { std::string user; Clock::time_point seen; };
    std::list<Entry> order;
    std::unordered_map<std::string,std::list<Entry>::iterator> active;
    Changes dirty;
};
