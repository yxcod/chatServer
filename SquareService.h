#pragma once
#include <json/json.h>
#include <string>
namespace square
{
struct Service
{
    static Json::Value handle(const Json::Value &, const std::string &actor, bool admin = false);
};
} // namespace square
