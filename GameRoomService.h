#pragma once
#include <json/json.h>
#include <functional>
#include <string>
#include <unordered_set>
#include <unordered_map>

// A reply goes only to the requester. A committed revision also goes to the players.
struct GameRoomResult {
    Json::Value reply;
    Json::Value update;
    std::unordered_map<std::string, Json::Value> personalUpdates;
    std::unordered_set<std::string> recipients;
};

GameRoomResult handleGameRoom(const std::string& user, const Json::Value& request,
                              const std::function<std::string()>& newId);
