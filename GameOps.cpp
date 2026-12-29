#include "GamePacks.h"
#include "HunterModel.h"
#include <openssl/rand.h>
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>

namespace livegames {
namespace {
using Number = std::int64_t;
#include "SqlAccess.inl"
#include "HunterSession.inl"
#include "GameRelease.inl"
#include "GameOpsDao.inl"
#include "GameOpsService.inl"
}

// Game tickets are opaque, scoped to hunter commands and never create a chat session.
string gameLogin(const string& account,std::uint64_t version){
    unsigned char random[32];
    need(RAND_bytes(random,32)==1,500);
    string token="bh8."+hex(random,32);
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    gameauth::save(*db,account,version,token);
    db->commit();
    return token;
}
string gameActor(const string& token){
    if(token.size()!=68 || token.compare(0,4,"bh8.")!=0)return {};
    auto db=DatabaseConnectionPool::instance().acquire();
    return gameauth::actor(*db,token);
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
