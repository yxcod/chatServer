#pragma once
#include "SystemNoticeModel.h"
namespace sql { class Connection; }
namespace notices {
class SystemNoticeDao {
public:
    // Caller owns the business transaction. Returns the canonical WS recipient.
    static std::string append(sql::Connection& db, const SystemNoticeModel& notice);
    static void removed(sql::Connection& db, const std::string& account, std::uint64_t group,
                        const std::string& name, std::int64_t at);
    static Page load(const std::string& actor, std::int64_t before, std::int64_t through, int limit);
};
}
