#pragma once
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// One ChatServer process serves the app and the admin console. Never persist codes.
class PasswordRecovery
{
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    static constexpr auto lifetime = std::chrono::minutes(15);
    struct Notice {
        std::string account;
        std::uint64_t serial;
        Time expires;
    };
    enum Result { ok = 100, invalid = 103, expired = 104, locked = 105, busy = 106 };

    static PasswordRecovery& instance()
    {
        static PasswordRecovery store;
        return store;
    }

    // Bound unauthenticated work before the DB lookup, even for unknown accounts.
    bool allow(const std::string& ip, Time now = Clock::now())
    {
        std::lock_guard<std::mutex> guard(lock);
        if (now >= resetAt) {
            sources.clear();
            resetAt = now + std::chrono::minutes(1);
        }
        if (sources.size() >= 4096 && !sources.count(ip)) return false;
        auto& requests = sources[ip];
        if (requests >= 30) return false;
        ++requests;
        return true;
    }

    int issue(const std::string& account, const std::string& credential, Time now = Clock::now())
    {
        std::lock_guard<std::mutex> guard(lock);
        prune(now);
        auto it = entries.find(account);
        if (it != entries.end() && it->second.credential == credential)
            return it->second.attempts ? ok : locked;
        if (entries.size() >= 2048) return busy;
        // Rejection sampling keeps all 10,000 values equally likely, including 0000.
        std::uint16_t value;
        do {
            if (RAND_bytes(reinterpret_cast<unsigned char*>(&value), sizeof(value)) != 1)
                return busy;
        } while (value >= 60000);
        auto code = std::to_string(10000 + value % 10000).substr(1);
        entries[account] = {{account, ++serial, now + lifetime}, credential, code, 5};
        return ok;
    }

    int consume(const std::string& account, const std::string& credential,
                const std::string& code, Time now = Clock::now())
    {
        std::lock_guard<std::mutex> guard(lock);
        auto it = entries.find(account);
        if (it == entries.end() || now >= it->second.notice.expires ||
            it->second.credential != credential) return expired;
        auto& entry = it->second;
        if (!entry.attempts) return locked;
        if (code.size() != 4 || CRYPTO_memcmp(entry.code.data(), code.data(), 4) != 0)
            return --entry.attempts ? invalid : locked;
        entries.erase(it);
        return ok;
    }

    void removeExpired()
    {
        std::lock_guard<std::mutex> guard(lock);
        prune(Clock::now());
    }

    void cancel(const std::string& account)
    {
        std::lock_guard<std::mutex> guard(lock);
        entries.erase(account);
    }

    std::vector<Notice> list(Time now = Clock::now())
    {
        std::lock_guard<std::mutex> guard(lock);
        prune(now);
        std::vector<Notice> result;
        for (const auto& pair : entries)
            if (pair.second.attempts) result.push_back(pair.second.notice);
        std::sort(result.begin(), result.end(), [](const Notice& a, const Notice& b) {
            return a.serial > b.serial;
        });
        return result;
    }

    std::string reveal(const std::string& account, const std::string& id, Time now = Clock::now())
    {
        std::lock_guard<std::mutex> guard(lock);
        auto it = entries.find(account);
        if (it == entries.end() || !it->second.attempts || now >= it->second.notice.expires ||
            std::to_string(it->second.notice.serial) != id) return {};
        return it->second.code;
    }

private:
    struct Entry {
        Notice notice;
        std::string credential, code;
        int attempts;
    };
    void prune(Time now)
    {
        for (auto it = entries.begin(); it != entries.end(); ) {
            if (now >= it->second.notice.expires) it = entries.erase(it);
            else ++it;
        }
    }
    std::mutex lock;
    std::uint64_t serial = 0;
    std::map<std::string, Entry> entries;
    Time resetAt{};
    std::map<std::string, int> sources;
};
