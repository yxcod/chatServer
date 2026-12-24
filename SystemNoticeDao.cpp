#include "SystemNoticeDao.h"
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <stdexcept>

namespace notices {
namespace {
using std::string;
using Args = std::vector<string>;
using Db = sql::Connection;
using Row = sql::ResultSet;

auto prepare(Db& db, const string& query, const Args& args) {
    std::unique_ptr<sql::PreparedStatement> cmd(db.prepareStatement(query));
    unsigned i = 0;
    for (const auto& value : args) cmd->setString(++i, value);
    return cmd;
}
template<class F>
void query(Db& db, const string& statement, const Args& args, F consume) {
    auto cmd = prepare(db, statement, args);
    std::unique_ptr<Row> rows(cmd->executeQuery());
    while (rows->next()) consume(*rows);
}
string lookup(Db& db, const string& statement, const string& key) {
    string result;
    query(db, statement, {key}, [&](Row& r) { result = r.getString(1).asStdString(); });
    if (result.empty()) throw std::runtime_error("Notice recipient unavailable");
    return result;
}
}

string SystemNoticeDao::append(Db& db, const SystemNoticeModel& n) {
    if (db.getAutoCommit()) throw std::logic_error("Notice requires transaction");
    // An unclaimed gift can outlive the recipient account. Its refund must
    // still be posted without recreating a deleted account's inbox.
    string account;
    query(db, "SELECT userAccount FROM login WHERE id=CAST(? AS UNSIGNED) AND isBan<>2",
          {n.owner}, [&](Row& r) { account = r.getString(1).asStdString(); });
    if (account.empty() && n.kind=="gift_missed") return {};
    if (account.empty()) throw std::runtime_error("Notice recipient unavailable");
    // The unique owner row serializes writers until commit. No sequence holes
    // after rollback and no other account can advance this reader's cursor.
    prepare(db, "INSERT INTO system_notice_state(owner_id,latest_seq) VALUES(?,1) "
                "ON DUPLICATE KEY UPDATE latest_seq=latest_seq+1", {n.owner})->executeUpdate();
    auto insert = prepare(db, "INSERT INTO system_notice(owner_id,seq,kind,reference_id,label,amount,created_ms) "
                              "SELECT owner_id,latest_seq,?,?,?,?,? FROM system_notice_state WHERE owner_id=?",
                          {n.kind,n.reference,n.label,std::to_string(n.amount),std::to_string(n.created),n.owner});
    if (insert->executeUpdate()!=1) throw std::runtime_error("Notice insert failed");
    return account;
}

void SystemNoticeDao::removed(Db& db, const string& account, std::uint64_t group,
                              const string& name, std::int64_t at) {
    auto id = lookup(db,"SELECT CAST(id AS CHAR) FROM login WHERE userAccount=?",account);
    append(db,{id,0,"group_removed",std::to_string(group),name,0,at});
}

Page SystemNoticeDao::load(const string& actor, std::int64_t before, std::int64_t through, int limit) {
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Page page;
    auto& state = page.state;
    state.owner = lookup(*db,"SELECT CAST(id AS CHAR) FROM login WHERE userAccount=? AND isBan=0",actor);
    if (through>0) {
        // Never consume a newer notification that arrived while a page was open.
        auto update = prepare(*db, "UPDATE system_notice_state SET read_seq=? "
                                   "WHERE owner_id=? AND read_seq<? AND latest_seq>=?",
                              {std::to_string(through),state.owner,std::to_string(through),std::to_string(through)});
        update->executeUpdate();
    }
    query(*db, "SELECT latest_seq,read_seq FROM system_notice_state WHERE owner_id=?", {state.owner},
          [&](Row& r){ state.latest=r.getInt64(1); state.read=r.getInt64(2); });
    if (state.latest && limit>0) {
        const auto last = before>0 && before<=state.latest ? before-1 : state.latest;
        auto cmd = prepare(*db, "SELECT seq,kind,reference_id,label,amount,created_ms FROM system_notice "
                               "WHERE owner_id=? AND seq<=? ORDER BY seq DESC LIMIT ?",
                           {state.owner,std::to_string(last)});
        cmd->setInt(3,limit);
        std::unique_ptr<Row> r(cmd->executeQuery());
        while (r->next()) {
            page.rows.push_back({state.owner,r->getInt64(1),r->getString(2).asStdString(),
                r->getString(3).asStdString(),r->getString(4).asStdString(),r->getInt(5),r->getInt64(6)});
        }
    }
    db->commit();
    return page;
}
}
