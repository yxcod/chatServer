#pragma once
#include "DriveModel.h"
#include <json/json.h>
#include <string_view>
#include <filesystem>
namespace drive {
constexpr std::int64_t quota = 5LL*1024*1024*1024;
struct Access { std::string key,digest; std::uint64_t size=0; };
struct Service {
    static Json::Value handle(const Json::Value&,const std::string&,const std::string& ticket={},const std::string& session={});
    static Json::Value upload(const Json::Value&,const std::string&,std::string_view,const std::string& ticket={});
    static std::filesystem::path download(const std::string&,const std::string&,const std::string&,const std::string& ticket={},Access* access=nullptr,const std::string& proof={});
    static Json::Value manageProducts(const Json::Value&,const std::string& admin);
    static Json::Value pair(const Json::Value&,const std::string&);
    static void migrate();
    static void collect();
};
}
