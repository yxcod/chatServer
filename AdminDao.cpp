#include "AdminDao.h"
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <stdexcept>

namespace consoleapp
{
namespace
{
using Args = std::vector<std::string>;
using Row = sql::ResultSet;
using Db = sql::Connection;
auto prepare(Db &db, const std::string &query, const Args &args)
{
    std::unique_ptr<sql::PreparedStatement> cmd(db.prepareStatement(query));
    unsigned i = 0;
    for (const auto &arg : args)
        cmd->setString(++i, arg);
    return cmd;
}
template <class F> void read(Db &db, const std::string &query, const Args &args, F consume)
{
    auto cmd = prepare(db, query, args);
    std::unique_ptr<Row> rows(cmd->executeQuery());
    while (rows->next())
        consume(*rows);
}
int write(Db &db, const std::string &query, const Args &args)
{
    return prepare(db, query, args)->executeUpdate();
}
int countRows(Db &db, const std::string &from, const Args &args)
{
    int n = 0;
    read(db, "SELECT COUNT(*) " + from, args, [&](Row &r) { n = r.getInt(1); });
    return n;
}
void appendEvent(Db &db, const AdminEventModel &e)
{
    // Login events have a result code but no operator reason. Use their existing
    // text slot for the coarse region only, preserving the schema and retention.
    const auto &detail = e.kind == "login" ? e.loginRegion : e.reason;
    write(db,
          "INSERT INTO admin_event(at_ms,kind,actor,account,reason,expires_ms,result_code,otp_step)"
          " VALUES(?,?,?,?,?,?,?,NULLIF(?, '0'))",
          {std::to_string(e.at), e.kind, e.actor, e.account, detail, std::to_string(e.expires),
           std::to_string(e.result), std::to_string(e.otpStep)});
}
const std::string joinProfile = " FROM login l LEFT JOIN userinfo u ON u.userName=l.userAccount ";
} // namespace

namespace
{
// Only chat history and its derived data. No account, resource, media or social tables.
constexpr const char *chatTables[] = {
    "groupMsgRead", "groupMessage", "groupConversations", "chatrecord",
    "private_chat_history_visibility", "conversations", "voiceTranscription"
};
}
AdminSafetyModel AdminDao::safety()
{
    auto db = DatabaseConnectionPool::instance().acquire();
    AdminSafetyModel state;
    state.phase = -1;
    read(*db, "SELECT singleton,phase,generation,proof FROM admin_safety WHERE singleton=1", {}, [&](Row &r) {
        state = {r.getInt(1), r.getInt(2), r.getUInt64(3), r.getString(4).asStdString()};
    });
    if (state.phase < 0 || state.phase > 2 || (state.phase && !state.generation) ||
        (state.generation && state.proof.size() != 512))
        throw std::runtime_error("Invalid admin_safety state");
    return state;
}

bool AdminDao::transition(const AdminSafetyModel &before, const AdminSafetyModel &after, AdminEventModel event)
{
    const bool starting = before.phase == 0 && after.phase == 2;
    if (starting) {
        if (after.generation <= before.generation || after.proof.size() != 512) return false;
    } else if (!((before.phase == 2 && after.phase == 1) || (before.phase == 1 && after.phase == 0)) ||
               before.generation != after.generation || before.proof != after.proof) return false;
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    if (starting) {
        for (const auto table : chatTables)
            read(*db, std::string("SELECT 1 FROM ") + table + " LIMIT 0", {}, [](Row &) {});
    }
    if (write(*db, "UPDATE admin_safety SET phase=?,generation=?,proof=?"
                   " WHERE singleton=1 AND phase=? AND generation=?",
              {std::to_string(after.phase), std::to_string(after.generation), after.proof,
               std::to_string(before.phase), std::to_string(before.generation)}) != 1)
        return false;
    if (starting)
        write(*db, "UPDATE login SET sessionVersion=sessionVersion+1", {});
    appendEvent(*db, event);
    db->commit();
    return true;
}

// Each batch holds the lock row until commit. A retry after restart starts at table zero.
bool AdminDao::clearChatBatch(unsigned &table)
{
    constexpr auto size = sizeof(chatTables) / sizeof(chatTables[0]);
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    int phase = -1;
    read(*db, "SELECT phase FROM admin_safety WHERE singleton=1 FOR UPDATE", {},
         [&](Row &r) { phase = r.getInt(1); });
    if (phase != 2 || table >= size) throw std::runtime_error("Inactive chat cleanup");
    const int changed = write(*db, std::string("DELETE FROM ") + chatTables[table] + " LIMIT 1000", {});
    db->commit();
    if (changed < 1000) ++table;
    return table == size;
}

Page<Account> AdminDao::users(const std::string &query, int state, int offset, const std::string &id,
                              const Args *online)
{
    Page<Account> out;
    if (online && online->empty())
        return out;
    auto db = DatabaseConnectionPool::instance().acquire();
    std::string filter = " WHERE 1=1";
    Args args;
    if (!id.empty())
    {
        filter += " AND l.id=CAST(? AS UNSIGNED)";
        args.push_back(id);
    }
    if (state >= 0)
    {
        filter += " AND l.isBan=?";
        args.push_back(std::to_string(state));
    }
    if (!query.empty())
    {
        filter += " AND (LOCATE(?,l.userAccount)>0 OR LOCATE(?,u.nickName)>0 OR CAST(u.userId AS CHAR)=?)";
        args.insert(args.end(), {query, query, query});
    }
    if (online)
    {
        filter += " AND l.userAccount IN (?";
        for (size_t i = 1; i < online->size(); ++i)
            filter += ",?";
        filter += ")";
        args.insert(args.end(), online->begin(), online->end());
    }
    out.total = countRows(*db, joinProfile + filter, args);
    read(*db,
         "SELECT CAST(l.id AS CHAR),COALESCE(CAST(u.userId AS CHAR),''),l.userAccount,"
         "COALESCE(u.nickName,''),COALESCE(u.region,''),COALESCE(u.signature,''),l.isBan,"
         "COALESCE(u.createTime,0),CAST(l.sessionVersion AS CHAR),COALESCE(b.expires_ms,0),"
         "COALESCE(b.reason,''),COALESCE((SELECT MAX(a.last_ms) FROM admin_activity a WHERE "
         "a.login_id=l.id),0),"
         "COALESCE(ok.at_ms,0),COALESCE(ok.reason,'')" +
             joinProfile + " LEFT JOIN admin_ban b ON b.login_id=l.id"
             " LEFT JOIN admin_event ok ON ok.id=(SELECT e.id FROM admin_event e WHERE "
             "e.account=CONVERT(l.userAccount USING utf8mb4) COLLATE utf8mb4_0900_ai_ci "
             "AND e.kind='login' AND e.result_code=100 ORDER BY e.at_ms DESC,e.id DESC LIMIT 1)" + filter +
             " ORDER BY l.id DESC LIMIT 20 OFFSET " + std::to_string(offset),
         args, [&](Row &r) {
             Account a;
             a.id = r.getString(1);
             a.userId = r.getString(2);
             a.name = r.getString(3);
             a.nick = r.getString(4);
             a.region = r.getString(5);
             a.signature = r.getString(6);
             a.state = r.getInt(7);
             a.created = r.getUInt64(8);
             a.version = r.getString(9);
             a.ban = {a.id, r.getUInt64(10), r.getString(11)};
             a.last = r.getUInt64(12);
             a.lastLogin = r.getUInt64(13);
             a.lastLoginRegion = r.getString(14);
             out.rows.push_back(a);
         });
    if (!id.empty() && !out.rows.empty())
    {
        auto &a = out.rows.front();
        a.friends = countRows(*db, "FROM friendrelation WHERE status=1 AND (fromUserId=? OR toUserId=?)",
                              {a.name, a.name});
        a.groups = countRows(*db, "FROM groupMember WHERE isQuit=0 AND userId=?", {a.name});
    }
    return out;
}

void AdminDao::event(const AdminEventModel &e)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    appendEvent(*db, e);
}

Page<AdminEventModel> AdminDao::events(const std::string &scope, const std::string &account, int offset)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    Page<AdminEventModel> out;
    std::string from = " FROM admin_event WHERE ";
    if (scope == "login")
        from += "kind='login'";
    else if (scope == "penalty")
        from += "kind IN ('ban','unban','expire','kick')";
    else
        from += "kind<>'login'";
    Args args;
    if (!account.empty())
    {
        from += " AND account=?";
        args.push_back(account);
    }
    out.total = countRows(*db, from, args);
    read(*db,
         "SELECT CAST(id AS CHAR),kind,actor,account,reason,at_ms,expires_ms,result_code" + from +
             " ORDER BY id DESC LIMIT 20 OFFSET " + std::to_string(offset),
         args, [&](Row &r) {
             AdminEventModel e;
             e.id = r.getString(1);
             e.kind = r.getString(2);
             e.actor = r.getString(3);
             e.account = r.getString(4);
             if (e.kind == "login")
                 e.loginRegion = r.getString(5);
             else
                 e.reason = r.getString(5);
             e.at = r.getUInt64(6);
             e.expires = r.getUInt64(7);
             e.result = r.getInt(8);
             out.rows.push_back(e);
         });
    return out;
}

std::string AdminDao::change(const std::string &id, const std::string &version, AdminEventModel e)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false); // PooledConnection rolls back on every early exit.
    int state = -1;
    std::string current;
    read(*db,
         "SELECT userAccount,isBan,CAST(sessionVersion AS CHAR) FROM login"
         " WHERE id=CAST(? AS UNSIGNED) FOR UPDATE",
         {id}, [&](Row &r) {
             e.account = r.getString(1);
             state = r.getInt(2);
             current = r.getString(3);
         });
    const bool automatic = e.kind == "expire";
    const bool release = e.kind == "unban" || automatic;
    if (state != (release ? 1 : 0) || (!automatic && version != current))
        return {};
    if (automatic)
    {
        if (write(*db,
                  "DELETE FROM admin_ban WHERE login_id=CAST(? AS UNSIGNED)"
                  " AND expires_ms>0 AND expires_ms<=?",
                  {id, std::to_string(e.at)}) != 1)
            return {};
    }
    else if (release)
    {
        write(*db, "DELETE FROM admin_ban WHERE login_id=CAST(? AS UNSIGNED)", {id});
    }
    else if (e.kind == "ban")
    {
        write(*db, "INSERT INTO admin_ban(login_id,expires_ms,reason) VALUES(?,?,?)",
              {id, std::to_string(e.expires), e.reason});
    }
    else if (e.kind != "kick")
        return {};
    if (write(*db, "UPDATE login SET isBan=?,sessionVersion=sessionVersion+1 WHERE id=CAST(? AS UNSIGNED)",
              {e.kind == "ban" ? "1" : "0", id}) != 1)
        throw std::runtime_error("account change");
    appendEvent(*db, e);
    db->commit();
    return e.account;
}

bool AdminDao::resetPassword(const std::string &id, const std::string &version, AdminEventModel e,
                             const std::string &digest, const std::string &salt,
                             const std::function<bool(const std::string &)> &reserveOffline)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    e.kind = "resetPassword";
    e.account.clear();
    read(*db, "SELECT userAccount FROM login WHERE id=CAST(? AS UNSIGNED) AND isBan=0"
              " AND CAST(sessionVersion AS CHAR)=? FOR UPDATE",
         {id, version}, [&](Row &r) { e.account = r.getString(1); });
    if (e.account.empty() || !reserveOffline(e.account))
        return false;
    if (write(*db, "UPDATE login SET password=?,salt=?,sessionVersion=sessionVersion+1"
                   " WHERE id=CAST(? AS UNSIGNED) AND isBan=0",
              {digest, salt, id}) != 1)
        return false;
    appendEvent(*db, e);
    db->commit();
    return true;
}

void AdminDao::expire(Millis now)
{
    Args ids;
    {
        auto db = DatabaseConnectionPool::instance().acquire();
        read(*db,
             "SELECT CAST(login_id AS CHAR) FROM admin_ban WHERE expires_ms>0 AND expires_ms<=?"
             " ORDER BY expires_ms LIMIT 100",
             {std::to_string(now)}, [&](Row &r) { ids.push_back(r.getString(1)); });
    }
    for (const auto &id : ids)
        change(id, "", {"", "expire", "system", "", "", now});
}

void AdminDao::flush(const std::map<std::string, Millis> &activity, AdminOnlineModel sample)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    if (sample.minute)
        write(*db, "INSERT INTO admin_online VALUES(?,?) ON DUPLICATE KEY UPDATE users_online=?",
              {std::to_string(sample.minute), std::to_string(sample.online), std::to_string(sample.online)});
    for (auto it = activity.begin(); it != activity.end();)
    {
        std::string query = "INSERT INTO admin_activity(day_ms,login_id,last_ms) ";
        Args args;
        for (int i = 0; i < 100 && it != activity.end(); ++it, ++i)
        {
            if (i)
                query += " UNION ALL ";
            query += "SELECT CAST(? AS UNSIGNED),id,CAST(? AS UNSIGNED) FROM login WHERE userAccount=?";
            args.insert(args.end(),
                        {std::to_string(midnight(it->second)), std::to_string(it->second), it->first});
        }
        write(*db, query + " ON DUPLICATE KEY UPDATE last_ms=GREATEST(last_ms,VALUES(last_ms))", args);
    }
}

void AdminDao::prune(Millis now)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    write(*db, "DELETE FROM admin_online WHERE minute_ms<? LIMIT 5000", {std::to_string(now - 7 * day)});
    write(*db, "DELETE FROM admin_event WHERE kind='login' AND at_ms<? LIMIT 5000",
          {std::to_string(now - 90 * day)});
}

Overview AdminDao::overview(Millis today, Millis now)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    Overview out;
    read(*db, "SELECT COUNT(*),COALESCE(SUM(isBan=1),0),COALESCE(SUM(isBan=2),0) FROM login", {},
         [&](Row &r) {
             out.total = r.getInt(1);
             out.banned = r.getInt(2);
             out.deleted = r.getInt(3);
         });
    out.active = countRows(*db, "FROM admin_activity WHERE day_ms=?", {std::to_string(today)});
    read(*db, "SELECT COUNT(DISTINCT login_id) FROM admin_activity WHERE last_ms>=?",
         {std::to_string(now - 300000)}, [&](Row &r) { out.recent = r.getInt(1); });
    out.registrations.resize(7);
    const auto start = today - 6 * day;
    read(*db,
         "SELECT FLOOR((createTime-?)/86400000),COUNT(*) FROM userinfo"
         " WHERE createTime>=? AND createTime<? GROUP BY 1",
         {std::to_string(start), std::to_string(start), std::to_string(today + day)},
         [&](Row &r) { out.registrations.at(r.getInt(1)) = r.getInt(2); });
    read(*db, "SELECT minute_ms,users_online FROM admin_online WHERE minute_ms>=? ORDER BY minute_ms",
         {std::to_string(now - 3600000)},
         [&](Row &r) { out.history.push_back({r.getUInt64(1), r.getInt(2)}); });
    return out;
}
} // namespace consoleapp
