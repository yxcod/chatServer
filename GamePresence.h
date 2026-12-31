#pragma once

#include <chrono>
#include <string>
#include <unordered_map>
#include <unordered_set>

// Guarded by the chat connection mutex. No room IDs, opponents or match data.
class GamePresence
{
public:
    using Clock = std::chrono::steady_clock;
    using Viewers = std::unordered_set<std::string>;

    static bool knownGame(const std::string& id)
    {
        return id == "bug_hunter" || id == "arena" || id == "mahjong" || id == "gomoku" || id == "xiangqi";
    }

    // Only a transition invalidates an open profile. Ordinary pings just renew.
    Viewers heartbeat(const std::string& user, const std::string& id,
                      Clock::time_point now = Clock::now(), bool* started = nullptr)
    {
        if (started) *started = false;
        const auto next = knownGame(id) ? id : std::string{};
        const auto previous = games_.find(user);
        if (previous == games_.end() && next.empty()) return {};
        const bool changed = previous == games_.end() || previous->second.value != next
            || previous->second.expires <= now;
        if (next.empty()) games_.erase(user);
        else games_[user] = {next, now + std::chrono::seconds(30)};
        if (!changed) return {};
        if (started) *started = !next.empty();

        Viewers viewers;
        for (auto it = watches_.begin(); it != watches_.end();)
        {
            if (it->second.expires <= now)
                it = watches_.erase(it);
            else
            {
                if (it->second.value == user) viewers.insert(it->first);
                ++it;
            }
        }
        return viewers;
    }

    // A connection has at most one foreground profile. Recheck access on every read.
    std::string watch(const std::string& viewer, const std::string& target,
                      bool allowed, Clock::time_point now = Clock::now())
    {
        if (!allowed || target.empty())
        {
            watches_.erase(viewer);
            return {};
        }
        watches_[viewer] = {target, now + std::chrono::seconds(45)};
        const auto it = games_.find(target);
        return it != games_.end() && it->second.expires > now ? it->second.value : "";
    }

    Viewers disconnect(const std::string& user)
    {
        watches_.erase(user);
        return heartbeat(user, "");
    }

private:
    struct Entry { std::string value; Clock::time_point expires; };
    std::unordered_map<std::string, Entry> games_, watches_;
};
