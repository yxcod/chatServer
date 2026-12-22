#pragma once
#include <string>
namespace consoleapp
{
void install();
void recordLogin(const std::string &account, int code);
void activity(const std::string &account);
} // namespace consoleapp
