#include "GamePacks.h"
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>

namespace livegames {
namespace {
using Number = std::int64_t;
#include "SqlAccess.inl"
#include "GameRelease.inl"
#include "GameOpsDao.inl"
#include "GameOpsService.inl"
}

Value handle(const Value& q,const string& admin) {
    const auto command=gameapi::command(q,admin);
    auto connection=DatabaseConnectionPool::instance().acquire();
    connection->setAutoCommit(false);
    const auto result=ops::run(*connection,command);
    connection->commit();
    return gameapi::reply(command,result);
}
}
