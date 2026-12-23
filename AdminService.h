#pragma once
#include <string>
#include <json/json.h>
namespace consoleapp
{
void install();
Json::Value safetyStatus();
void recordLogin(const std::string &account, int code, const std::string &peer,
                 const std::string &forwarded);
void activity(const std::string &account);
} // namespace consoleapp
