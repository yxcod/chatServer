#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace consoleapp
{
using Millis = std::uint64_t;
constexpr Millis day = 86400000;
inline Millis midnight(Millis ms)
{
    return ms - (ms + 8 * 3600000) % day;
}
struct UserReportModel
{
    std::string id, reporterId, targetId, category, description, decision, reviewer, reason;
    Millis created = 0, reviewed = 0, expires = 0;
    std::string reporter, target;
};
enum class ReportResult { accepted, duplicate, unavailable, limited };
struct AdminSafetyModel
{
    int singleton = 1, phase = 0;
    Millis generation = 0;
    std::string proof;
};
struct AdminBanModel
{
    std::string loginId;
    Millis expires = 0;
    std::string reason;
};
struct AdminEventModel
{
    std::string id, kind, actor, account, reason;
    Millis at = 0, expires = 0;
    int result = 0;
    Millis otpStep = 0;
    std::string loginRegion;
};
struct AdminActivityModel
{
    Millis dayMs;
    std::string loginId;
    Millis last;
};
struct AdminOnlineModel
{
    Millis minute;
    int online;
};
struct Account
{
    std::string id, userId, name, nick, region, signature, version;
    int state = 0, friends = 0, groups = 0;
    Millis created = 0, last = 0, lastLogin = 0;
    AdminBanModel ban;
    std::string lastLoginRegion;
};
struct Overview
{
    int total = 0, banned = 0, deleted = 0, active = 0, recent = 0;
    std::vector<int> registrations;
    std::vector<AdminOnlineModel> history;
};
template <class T> struct Page
{
    int total = 0;
    std::vector<T> rows;
};
} // namespace consoleapp
