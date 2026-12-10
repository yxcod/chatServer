#pragma once
#include <json/json.h>
#include <string>

std::string applyXiangqi(Json::Value& state, int seat, const Json::Value& action, bool& over);
