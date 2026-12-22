#pragma once
#include <string>
#include <json/json.h>
namespace consoleapp
{
void install();
Json::Value safetyStatus();
void recordLogin(const std::string &account, int code);
void activity(const std::string &account);
} // namespace consoleapp
