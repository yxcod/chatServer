#pragma once
#include <cstdint>
#include <json/json.h>
#include <string>
namespace circle
{
struct CircleModel
{
    std::int64_t id;
    std::uint64_t group;
    std::string kind, ref;
    std::int64_t changed;
    std::string payload;
};
struct CircleService
{
    static Json::Value handle(const Json::Value &, const std::string &);
};
} // namespace circle
