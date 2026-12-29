#pragma once
#include "AdminModel.h"
#include <map>
#include <memory>
#include <functional>
namespace consoleapp
{
struct AdminDao
{
    static ReportResult submitReport(const std::string &actor, const std::string &target,
                                     const std::string &category, const std::string &description, Millis now);
    static Page<UserReportModel> reports(bool reviewed, int offset);
    static int pendingReports();
    static AdminSafetyModel safety();
    static std::shared_ptr<void> mediaLease();
    static bool transition(const AdminSafetyModel &before, const AdminSafetyModel &after, AdminEventModel event);
    static bool clearChatBatch(unsigned &table);
    static Page<Account> users(const std::string &query, int state, int offset, const std::string &id,
                               const std::vector<std::string> *online);
    static Page<AdminEventModel> events(const std::string &scope, const std::string &account, int offset);
    static Overview overview(Millis today, Millis now);
    static void event(const AdminEventModel &);
    static std::string change(const std::string &id, const std::string &version, AdminEventModel e,
                              const std::string &reportId = {});
    static bool resetPassword(const std::string &id, const std::string &version, AdminEventModel event,
                              const std::string &digest, const std::string &salt,
                              const std::function<bool(const std::string &)> &reserveOffline);
    static void expire(Millis now);
    static void flush(const std::map<std::string, Millis> &activity, AdminOnlineModel sample);
    static void prune(Millis now);
};
} // namespace consoleapp
