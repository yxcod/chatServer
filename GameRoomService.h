#pragma once
#include <json/json.h>
#include <functional>
#include <chrono>
#include <string>
#include <unordered_set>
#include <unordered_map>

// A reply goes only to the requester. A committed revision also goes to the players.
struct GameRoomResult {
    // Only the transition into playing schedules a new real-time clock.
    std::string startArena;
    // Only a newly filled arena arms a selection timeout.
    std::chrono::steady_clock::time_point pickDeadline{};
    // The 60 Hz simulation can skip a broadcast without stopping the clock.
    bool arenaActive = false;
    std::chrono::steady_clock::time_point nextArenaTick{};
    Json::Value reply;
    Json::Value update;
    std::unordered_map<std::string, Json::Value> personalUpdates;
    std::unordered_set<std::string> recipients;
};

GameRoomResult handleGameRoom(const std::string& user, const Json::Value& request,
                              const std::function<std::string()>& newId);

// Live inputs do not contend with chat commands or require a room revision.
bool canUseGameRelay(const std::string& user, const std::string& roomId);
bool arenaInput(const std::string& user, const Json::Value& input, bool fast = false);
GameRoomResult advanceArena(const std::string& id);
GameRoomResult finishArenaPick(const std::string& id,
                               std::chrono::steady_clock::time_point deadline,
                               std::chrono::steady_clock::time_point now);

// Return only the other active seat. Never trust a destination from a client.
GameRoomResult gameSignal(const std::string& user, const Json::Value& request);
