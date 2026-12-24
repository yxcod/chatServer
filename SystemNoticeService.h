#pragma once
#include <json/json.h>
#include <string>

namespace notices {
class SystemNoticeService {
public:
    static Json::Value handle(const Json::Value& input, const std::string& actor);
};
}
