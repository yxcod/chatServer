#pragma once
#include <json/json.h>
#include <string>

class GameHistoryService
{
public:
    Json::Value sync(const std::string& owner, const Json::Value& request) const;
};
