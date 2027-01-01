#pragma once
#include <cstdint>
#include <json/json.h>
#include <string>
namespace flash
{
struct RoomModel
{
    std::int64_t id = 0;
    std::string creator, state;
    std::int64_t created = 0, expires = 0;
    std::string pin;
    Json::Value meta;
};
struct LinkModel
{
    std::int64_t room;
    std::string account;
};
struct HistoryModel
{
    std::int64_t room;
    std::string key;
    int part;
    std::int64_t sent;
    std::string packet;
};
struct Service
{
    static Json::Value handle(const Json::Value &, const std::string &);
    static void collect();
};
} // namespace flash
