#pragma once
#include <json/json.h>
#include <string>
namespace plans {
struct PlanService {
    static Json::Value handle(const Json::Value&,const std::string&);
    static void tick();
};
}
