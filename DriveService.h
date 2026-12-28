#pragma once
#include "DriveModel.h"
#include <json/json.h>
#include <string_view>
#include <filesystem>
namespace drive {
constexpr std::int64_t quota = 5LL*1024*1024*1024;
struct Service {
    static Json::Value handle(const Json::Value&,const std::string&);
    static Json::Value upload(const Json::Value&,const std::string&,std::string_view);
    static std::filesystem::path download(const std::string&,const std::string&,const std::string&);
    static void collect();
};
}
