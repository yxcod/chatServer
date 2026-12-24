#pragma once
#include <json/json.h>
#include <string>
namespace points {
class PointsService {
public:
    static Json::Value handle(const Json::Value& input, const std::string& actor,
                              const std::string& admin = {});
};
}
