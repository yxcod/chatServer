#include "CircleService.h"
#include "DatabaseConnectionPool.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <utility>
#include <vector>
namespace circle
{
namespace
{
using std::string;
using Number = std::int64_t;
using V = Json::Value;
using Db = sql::Connection;
using Row = sql::ResultSet;
using Args = std::vector<string>;
using std::to_string;
auto prepare(Db &db, const string &query, const Args &args)
{
    std::unique_ptr<sql::PreparedStatement> cmd(db.prepareStatement(query));
    unsigned i = 0;
    for (auto &a : args)
        cmd->setString(++i, a);
    return cmd;
}
template <class F> void read(Db &db, const string &query, const Args &args, F consume)
{
    auto cmd = prepare(db, query, args);
    std::unique_ptr<Row> rows(cmd->executeQuery());
    while (rows->next())
        consume(*rows);
}
string col(Row &r, int i)
{
    return r.getString(i).asStdString();
}
string one(Db &db, const string &query, const Args &args = {})
{
    string value;
    read(db, query, args, [&](Row &r) { value = col(r, 1); });
    return value;
}
int write(Db &db, const string &query, const Args &args)
{
    return prepare(db, query, args)->executeUpdate();
}
Number clockMs(Db &db)
{
    return std::stoll(one(db, "SELECT CAST(UNIX_TIMESTAMP(NOW(3))*1000 AS SIGNED)"));
}
void check(bool ok, int code = 403)
{
    if (!ok)
        throw code;
}

V array()
{
    return V(Json::arrayValue);
}
V object()
{
    return V(Json::objectValue);
}
V parse(const string &text)
{
    Json::CharReaderBuilder r;
    V v;
    string errors;
    std::istringstream stream(text);
    check(Json::parseFromStream(r, stream, &v, &errors) && v.isObject(), 503);
    return v;
}
string encode(const V &v)
{
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    w["emitUTF8"] = true;
    return Json::writeString(w, v);
}
string text(const V &v, size_t limit, bool optional = false)
{
    if (optional && v.isNull())
        return {};
    check(v.isString(), 400);
    auto s = v.asString();
    check(s.size() <= limit && s.find('\0') == string::npos, 400);
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == string::npos)
    {
        check(optional, 400);
        return {};
    }
    return s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}
Number number(const V &v, Number lo = 1, Number hi = 9007199254740991LL)
{
    check(v.isInt64() && v.asInt64() >= lo && v.asInt64() <= hi, 400);
    return v.asInt64();
}
bool among(const string &s, std::initializer_list<string> keys)
{
    return std::find(keys.begin(), keys.end(), s) != keys.end();
}
int pick(int n)
{
    static thread_local std::mt19937 rng(std::random_device{}());
    return std::uniform_int_distribution<int>(0, n - 1)(rng);
}
struct CircleDao
{
    Db &db;
    string g;
    std::vector<CircleModel> load(const string &where, Args args)
    {
        args.insert(args.begin(), g);
        std::vector<CircleModel> rows;
        read(db, "SELECT id,gid,kind,ref_key,changed,payload FROM qx_circle WHERE gid=? AND " + where, args,
             [&](Row &r) {
                 rows.push_back(
                     {r.getInt64(1), std::stoull(col(r, 2)), col(r, 3), col(r, 4), r.getInt64(5), col(r, 6)});
             });
        return rows;
    }
    void save(const string &kind, const string &ref, Number at, const string &data)
    {
        check(data.size() < 2000000, 413);
        auto rows = load("kind=? AND ref_key=? FOR UPDATE", {kind, ref});
        if (rows.empty())
            write(db, "INSERT INTO qx_circle(gid,kind,ref_key,changed,payload) VALUES(?,?,?,?,?)",
                  {g, kind, ref, to_string(at), data});
        else
            write(db, "UPDATE qx_circle SET changed=?,payload=? WHERE id=?",
                  {to_string(at), data, to_string(rows[0].id)});
    }
    void drop(const string &kind, const string &ref)
    {
        write(db, "DELETE FROM qx_circle WHERE gid=? AND kind=? AND ref_key=?", {g, kind, ref});
    }
};
constexpr Number day = 86400000;
Number today(Number now)
{
    return (now + 8 * 3600000) / day;
}
struct Room
{
    Db &db;
    const V &b;
    string me, g;
    Number now;
    CircleDao dao{db, g};
    bool admin = false, muted = false;
    V out = object();
    void status()
    {
        read(db,
             "SELECT m.role,m.isMuted FROM groupMember m JOIN groupChat c ON c.groupId=m.groupId WHERE "
             "m.groupId=? AND m.userId=? AND m.isQuit=0 AND c.isActive=1 FOR SHARE",
             {g, me}, [&](Row &r) {
                 admin = r.getInt64(1) >= 1;
                 muted = r.getInt64(2) != 0;
                 out["admin"] = admin;
                 out["muted"] = muted;
             });
        check(out.isMember("admin"));
    }
    V message(Row &r)
    {
        V m;
        m["id"] = Json::Int64(r.getInt64(1));
        m["sender"] = col(r, 2);
        m["type"] = int(r.getInt64(3));
        m["body"] = col(r, 4);
        m["at"] = Json::Int64(r.getInt64(5));
        return m;
    }
    V source(const string &id)
    {
        V m;
        read(db,
             "SELECT msgId,senderId,msgType,msgContent,sendTime FROM groupMessage WHERE groupId=? AND msgId=? "
             "AND isDeleted=0 AND msgType BETWEEN 1 AND 5",
             {g, id}, [&](Row &r) { m = message(r); });
        return m;
    }
    void search()
    {
        if (b.isMember("around"))
        {
            auto id = to_string(number(b["around"]));
            auto target = source(id);
            check(!target.isNull(), 404);
            const string sql = "SELECT msgId,senderId,msgType,msgContent,sendTime FROM groupMessage WHERE "
                               "groupId=? AND isDeleted=0 AND msgType BETWEEN 1 AND 5 AND msgId";
            std::vector<V> newer;
            read(db, sql + ">? ORDER BY msgId LIMIT 5", {g, id}, [&](Row &r) { newer.push_back(message(r)); });
            for (auto it = newer.rbegin(); it != newer.rend(); ++it)
                out["messages"].append(*it);
            out["messages"].append(target);
            read(db, sql + "<? ORDER BY msgId DESC LIMIT 5", {g, id},
                 [&](Row &r) { out["messages"].append(message(r)); });
            return;
        }
        string sql =
            "SELECT m.msgId,m.senderId,m.msgType,m.msgContent,m.sendTime FROM groupMessage m LEFT JOIN "
            "groupMember u ON m.groupId=u.groupId AND u.userId=m.senderId LEFT JOIN userinfo i ON "
            "i.userName=m.senderId WHERE m.groupId=? AND m.isDeleted=0 AND m.msgType BETWEEN 1 AND 5";
        Args args{g};
        auto q = text(b["q"], 180, true), sender = text(b["sender"], 96, true);
        if (!q.empty())
        {
            sql += " AND INSTR(LOWER(m.msgContent),LOWER(?))>0";
            args.push_back(q);
        }
        if (!sender.empty())
        {
            sql += " AND (m.senderId=? OR INSTR(u.groupNickName,?)>0 OR INSTR(i.nickName,?)>0)";
            args.insert(args.end(), {sender, sender, sender});
        }
        if (b.isMember("type"))
        {
            sql += " AND m.msgType=?";
            args.push_back(to_string(number(b["type"], 1, 5)));
        }
        if (b.isMember("from"))
        {
            auto start = number(b["from"]);
            sql += " AND m.sendTime>=? AND m.sendTime<?";
            args.push_back(to_string(start));
            args.push_back(to_string(start + day));
        }
        if (b.isMember("before"))
        {
            sql += " AND m.msgId<?";
            args.push_back(to_string(number(b["before"])));
        }
        out["messages"] = array();
        read(db, sql + " ORDER BY m.msgId DESC LIMIT 30", args,
             [&](Row &r) { out["messages"].append(message(r)); });
    }
    void reactions(bool change)
    {
        const bool priv = g == "0";
        string peer;
        if (priv)
        {
            peer = text(b["peer"], 96);
            check(peer != me);
            check(!one(db,
                       "SELECT 1 FROM friendrelation WHERE status=1 AND ((fromUserId=? AND toUserId=?) OR "
                       "(fromUserId=? AND toUserId=?)) LIMIT 1 FOR SHARE",
                       {me, peer, peer, me})
                       .empty());
            check(one(db,
                      "SELECT 1 FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) OR "
                      "(blockerUserName=? AND blockedUserName=?) LIMIT 1",
                      {me, peer, peer, me})
                      .empty());
        }
        const auto &ids = b["ids"];
        check(ids.isArray() && ids.size() <= 100 && (!change || ids.size() == 1), 400);
        out["reactions"] = object();
        if (ids.empty())
            return;
        string query = priv ? "SELECT r.msgId,r.id,r.sendUserId FROM chatrecord r LEFT JOIN "
                              "private_chat_history_visibility v ON v.conversationId=CONVERT(r.sessionId USING "
                              "utf8mb4) COLLATE utf8mb4_unicode_ci AND v.userId=? WHERE "
                              "r.id>COALESCE(v.deletedThroughRecordId,0) AND ((r.sendUserId=? AND "
                              "r.receiveId=?) OR (r.sendUserId=? AND r.receiveId=?)) AND r.msgId IN ("
                            : "SELECT msgId,msgId,senderId FROM groupMessage WHERE groupId=? AND isDeleted=0 "
                              "AND msgType BETWEEN 1 AND 5 AND msgId IN (";
        Args args = priv ? Args{me, me, peer, peer, me} : Args{g};
        for (auto &v : ids)
        {
            query += "?,";
            args.push_back(to_string(number(v)));
        }
        query.back() = ')';
        std::map<string, string> keys;
        read(db, query + (change ? " FOR UPDATE" : ""), args, [&](Row &r) {
            auto key = col(r, 1);
            if (priv)
                key += (col(r, 3) == me ? "m" : "p");
            keys[col(r, 2)] = key;
        });
        if (keys.empty())
        {
            check(!change, 404);
            return;
        }
        if (change)
        {
            check(!muted);
            string target = to_string(number(ids[0]));
            if (priv)
            {
                check(b["mine"].isBool(), 400);
                target += (b["mine"].asBool() ? "m" : "p");
            }
            string ref;
            for (auto &k : keys)
                if (k.second == target)
                {
                    check(ref.empty(), 409);
                    ref = k.first;
                }
            check(!ref.empty(), 404);
            auto rows = dao.load("kind='react' AND ref_key=? FOR UPDATE", {ref});
            V icons = rows.empty() ? object() : parse(rows[0].payload);
            auto emoji = to_string(number(b["emoji"], 0, 7));
            check(b["on"].isBool(), 400);
            if (b["on"].asBool())
                icons[emoji][me] = true;
            else
                icons[emoji].removeMember(me);
            if (icons[emoji].empty())
                icons.removeMember(emoji);
            if (icons.empty())
                dao.drop("react", ref);
            else
                dao.save("react", ref, now, encode(icons));
        }
        string clause = "kind='react' AND ref_key IN (";
        args.clear();
        for (auto &k : keys)
        {
            clause += "?,";
            args.push_back(k.first);
        }
        clause.back() = ')';
        for (auto &row : dao.load(clause, args))
            out["reactions"][keys.at(row.ref)] = parse(row.payload);
    }
    void marks(const string &kind)
    {
        read(db,
             "SELECT m.msgId,m.senderId,m.msgType,m.msgContent,m.sendTime FROM qx_circle c JOIN groupMessage m "
             "ON m.groupId=c.gid AND m.msgId=c.ref_key WHERE c.gid=? AND c.kind=? AND m.isDeleted=0 AND "
             "m.msgType BETWEEN 1 AND 5 ORDER BY c.changed DESC LIMIT 100",
             {g, kind}, [&](Row &r) { out[kind].append(message(r)); });
    }
    void mark(const string &kind)
    {
        check(admin && !muted && among(kind, {"pin", "star"}));
        auto id = to_string(number(b["id"]));
        check(!source(id).isNull(), 404);
        check(b["on"].isBool(), 400);
        if (!b["on"].asBool())
            dao.drop(kind, id);
        else
        {
            // Purge references to messages removed by the group history action.
            write(db,
                  "DELETE FROM qx_circle WHERE gid=? AND kind=? AND NOT EXISTS (SELECT 1 FROM groupMessage m "
                  "WHERE m.groupId=? AND m.msgId=qx_circle.ref_key AND m.isDeleted=0)",
                  {g, kind, g});
            check(dao.load("kind=? AND ref_key<>?", {kind, id}).size() < (kind == "pin" ? 5u : 100u), 409);
            dao.save(kind, id, now, "{}");
        }
    }
    void attendance(bool add)
    {
        auto records = dao.load("kind='sign' AND ref_key=?", {me});
        V log = records.empty() ? object() : parse(records[0].payload);
        auto d = today(now);
        if (add && log["day"].asInt64() != d)
        {
            log["streak"] = log["day"].asInt64() == d - 1 ? log["streak"].asInt() + 1 : 1;
            log["count"] = log["count"].asInt() + 1;
            log["day"] = Json::Int64(d);
            log["at"] = Json::Int64(now);
            dao.save("sign", me, now, encode(log));
        }
        if (log["day"].asInt64() < d - 1)
            log["streak"] = 0;
        log["done"] = log["day"].asInt64() == d;
        out["sign"] = log;
    }
    void ranks()
    {
        std::map<string, V> users;
        read(db,
             "SELECT "
             "m.userId,COALESCE(NULLIF(m.groupNickName,''),NULLIF(u.nickName,''),m.userId),COALESCE(p.high_"
             "score,0) FROM groupMember m JOIN login l ON l.userAccount=m.userId AND l.isBan=0 LEFT JOIN "
             "userinfo u ON u.userName=m.userId LEFT JOIN bh_player p ON p.owner_id=l.id WHERE m.groupId=? AND "
             "m.isQuit=0",
             {g}, [&](Row &r) {
                 auto &u = users[col(r, 1)];
                 u["account"] = col(r, 1);
                 u["name"] = col(r, 2);
                 u["score"] = Json::Int64(r.getInt64(3));
                 u["xp"] = 0;
             });
        for (auto &row : dao.load("kind IN ('sign','play')", {}))
        {
            if (!users.count(row.ref))
                continue;
            auto d = parse(row.payload);
            auto &u = users[row.ref];
            u["xp"] = u["xp"].asInt() + d["count"].asInt() * (row.kind == "sign" ? 10 : 3);
            if (row.kind == "sign")
            {
                u["streak"] = today(now) - d["day"].asInt64() <= 1 ? d["streak"].asInt() : 0;
                if (d["day"].asInt64() == today(now))
                    u["signed"] = d["at"];
            }
            else
                u["wins"] = d["wins"];
        }
        // Cap the chat contribution at ten distinct messages per day.
        read(db,
             "SELECT senderId,FLOOR((sendTime+28800000)/86400000),COUNT(DISTINCT LEFT(msgContent,128)) FROM "
             "groupMessage WHERE groupId=? AND isDeleted=0 AND msgType BETWEEN 1 AND 5 GROUP BY "
             "senderId,FLOOR((sendTime+28800000)/86400000)",
             {g}, [&](Row &r) {
                 auto a = col(r, 1);
                 if (!users.count(a))
                     return;
                 int count = (std::min<Number>)(10, r.getInt64(3));
                 auto &u = users[a];
                 u["xp"] = u["xp"].asInt() + count;
                 if (r.getInt64(2) == today(now) - 1)
                     u["talk"] = count;
             });
        Number xp = 0;
        out["users"] = array();
        for (auto &item : users)
        {
            xp += item.second["xp"].asInt();
            out["users"].append(item.second);
        }
        out["xp"] = Json::Int64(xp);
        out["gameStats"] = buildGameStats(true);
        attendance(false);
    }
    V gameRecord(const CircleModel &row)
    {
        auto v = parse(row.payload);
        auto k = row.kind;
        const bool ended = v["closed"].asBool() || (v["until"].asInt64() > 0 && v["until"].asInt64() <= now);
        std::vector<string> participants;
        std::set<string> seen;
        auto addPlayer = [&](const string &u) {
            if (!u.empty() && seen.insert(u).second)
                participants.push_back(u);
        };
        if (v["owner"].isString())
            addPlayer(v["owner"].asString());
        if (v["players"].isObject())
        {
            for (auto &name : v["players"].getMemberNames())
                addPlayer(name);
        }
        if (v["tries"].isObject())
        {
            for (auto &name : v["tries"].getMemberNames())
                addPlayer(name);
        }
        if (v["winner"].isString())
            addPlayer(v["winner"].asString());
        if (v["player"].isString())
            addPlayer(v["player"].asString());

        V summary;
        summary["id"] = Json::Int64(row.id);
        summary["kind"] = k;
        summary["owner"] = v["owner"];
        summary["title"] = v["title"];
        summary["at"] = v["at"];
        summary["ended"] = ended;
        summary["players"] = int(participants.empty() ? 1 : participants.size());
        summary["participants"] = array();
        for (size_t i = 0; i < participants.size() && i < 8; ++i)
            summary["participants"].append(participants[i]);
        if (v.isMember("mode"))
            summary["mode"] = v["mode"];
        if (v.isMember("result"))
            summary["result"] = v["result"];
        if (v["options"].isArray())
            summary["optionCount"] = int(v["options"].size());
        if (k == "draw")
        {
            if (v.isMember("winner"))
                summary["winner"] = v["winner"];
            if (ended || v["owner"] == me)
                summary["word"] = v["word"];
        }
        return summary;
    }
    V buildGameStats(bool includeLast)
    {
        // Strictly aggregate the 4 group games stored in qx_circle; never query built-in mini-games (bh_player).
        auto rows = dao.load("kind IN ('dice','wheel','truth','draw') ORDER BY id DESC", {});
        std::map<string, int> counts{{"dice", 0}, {"wheel", 0}, {"truth", 0}, {"draw", 0}};
        int totalPlayers = 0;
        for (auto &row : rows)
        {
            counts[row.kind]++;
            totalPlayers += gameRecord(row)["players"].asInt();
        }
        string topKind;
        int topCount = 0;
        for (auto &k : {"draw", "wheel", "truth", "dice"})
        {
            if (counts[k] > topCount)
            {
                topCount = counts[k];
                topKind = k;
            }
        }
        V stats;
        stats["totalGames"] = int(rows.size());
        stats["totalPlayers"] = totalPlayers;
        stats["topKind"] = topKind;
        V byKind = object();
        for (auto &kv : counts)
            byKind[kv.first] = kv.second;
        stats["byKind"] = byKind;
        if (includeLast && !rows.empty())
            stats["lastGame"] = gameRecord(rows[0]);
        return stats;
    }
    void gameHistory()
    {
        string filterKind = b.isMember("filter") ? text(b["filter"], 10, true) : "";
        string where;
        Args args;
        if (filterKind.empty() || filterKind == "all")
        {
            where = "kind IN ('dice','wheel','truth','draw')";
        }
        else
        {
            check(among(filterKind, {"dice", "wheel", "truth", "draw"}), 400);
            where = "kind=?";
            args.push_back(filterKind);
        }
        if (b.isMember("before"))
        {
            where += " AND id<?";
            args.push_back(to_string(number(b["before"])));
        }
        auto rows = dao.load(where + " ORDER BY id DESC LIMIT 21", args);
        const bool hasMore = rows.size() > 20;
        if (hasMore)
            rows.resize(20);
        out["items"] = array();
        for (auto &row : rows)
            out["items"].append(gameRecord(row));
        if (hasMore && !rows.empty())
            out["next"] = Json::Int64(rows.back().id);
        out["stats"] = buildGameStats(false);
    }
    void play(bool won)
    {
        auto rows = dao.load("kind='play' AND ref_key=?", {me});
        V d = rows.empty() ? object() : parse(rows[0].payload);
        if (d["day"].asInt64() != today(now))
        {
            d["day"] = Json::Int64(today(now));
            d["times"] = 0;
        }
        if (d["times"].asInt() < 5)
        {
            d["times"] = d["times"].asInt() + 1;
            d["count"] = d["count"].asInt() + 1;
        }
        if (won)
            d["wins"] = d["wins"].asInt() + 1;
        dao.save("play", me, now, encode(d));
    }
    V view(const CircleModel &row, bool brief = false)
    {
        auto v = parse(row.payload);
        auto k = row.kind;
        v["id"] = Json::Int64(row.id);
        v["kind"] = k;
        v["ended"] = v["closed"].asBool() || (v["until"].asInt64() > 0 && v["until"].asInt64() <= now);
        if (brief && k != "notice")
        {
            V summary;
            for (auto key : {"id", "kind", "owner", "title", "at", "ended"})
                summary[key] = v[key];
            return summary;
        }
        if (k == "poll")
        {
            V votes;
            v.removeMember("votes", &votes);
            v["mine"] = votes.get(me, array());
            v["counts"] = array();
            int sum = 0;
            for (unsigned i = 0; i < v["options"].size(); i++)
                v["counts"].append(0);
            for (auto &name : votes.getMemberNames())
            {
                if (!votes[name].isArray())
                    continue;
                ++sum;
                for (auto &choice : votes[name])
                {
                    auto &n = v["counts"][choice.asUInt()];
                    n = n.asInt() + 1;
                }
            }
            v["total"] = sum;
            if (!v["anonymous"].asBool())
                v["votes"] = votes;
        }
        if (k == "draw")
        {
            v.removeMember("tries");
            if (v["owner"] != me && !v["ended"].asBool())
                v.removeMember("word");
        }
        if (k == "notice")
        {
            v["ack"] = v["read"].isMember(me);
            if (!admin || brief)
                v.removeMember("read");
            else
            {
                v["pending"] = array();
                v["confirmed"] = array();
                read(db, "SELECT userId FROM groupMember WHERE groupId=? AND isQuit=0", {g}, [&](Row &r) {
                    auto a = col(r, 1);
                    v[v["read"].isMember(a) ? "confirmed" : "pending"].append(a);
                });
                v.removeMember("read");
            }
            if (!brief && v.isMember("image"))
                v["photo"] = source(to_string(v["image"].asInt64()));
        }
        if (brief)
        {
            V summary;
            for (auto key : {"id", "kind", "owner", "title", "ack", "at", "remind", "ended"})
                if (v.isMember(key))
                    summary[key] = v[key];
            return summary;
        }
        return v;
    }
    void create(const string &k)
    {
        check(among(k, {"poll", "chain", "notice", "dice", "wheel", "truth", "draw"}), 400);
        auto ref = text(b["token"], 60);
        auto exists = dao.load("kind=? AND ref_key=?", {k, ref});
        if (!exists.empty())
        {
            auto item = view(exists[0]);
            check(item["owner"] == me, 409);
            out["item"] = item;
            return;
        }
        auto last = dao.load("kind=? ORDER BY id DESC LIMIT 1", {k});
        if (!last.empty())
        {
            auto previous = parse(last[0].payload);
            if (previous["owner"] == me)
                check(now - previous["at"].asInt64() >= 1500, 429);
        }
        V v;
        v["owner"] = me;
        v["at"] = Json::Int64(now);
        if (k == "notice")
        {
            check(admin);
            v["title"] = text(b["title"], 240);
            v["body"] = text(b["body"], 6000);
            v["read"][me] = true;
            if (b.isMember("image"))
            {
                auto id = number(b["image"]);
                auto m = source(to_string(id));
                check(m["type"].asInt() == 2, 400);
                v["image"] = Json::Int64(id);
            }
        }
        else if (k == "poll" || k == "chain")
        {
            v["title"] = text(b["title"], 300);
            v["until"] = Json::Int64(now + number(b["minutes"], 1, 43200) * 60000);
            if (k == "chain")
                v["entries"] = array();
            else
            {
                check(b["multi"].isBool() && b["anonymous"].isBool(), 400);
                v["multi"] = b["multi"];
                v["anonymous"] = b["anonymous"];
                v["votes"] = object();
            }
        }
        else if (k == "draw")
        {
            auto &lines = b["lines"];
            check(lines.isArray() && lines.size() > 0 && lines.size() <= 150, 400);
            int total = 0;
            for (auto &line : lines)
            {
                check(line.isArray() && line.size() >= 5 && line.size() % 2 == 1, 400);
                total += line.size();
                check(total <= 8000, 400);
                for (unsigned i = 0; i < line.size(); i++)
                    number(line[i], 0, i ? 1000 : 5);
            }
            v["title"] = "你画我猜";
            v["lines"] = lines;
            v["word"] = text(b["word"], 60);
            v["until"] = Json::Int64(now + 5 * 60000);
        }
        else if (k == "dice")
        {
            v["result"] = 1 + pick(6);
            v["title"] = "掷出了 " + v["result"].asString() + " 点";
        }
        if (k == "poll" || k == "wheel" || k == "truth")
        {
            auto &list = b["options"];
            check(list.isArray() && list.size() >= 2 && list.size() <= 12, 400);
            std::set<string> unique;
            for (auto &item : list)
            {
                auto s = text(item, 180);
                check(unique.insert(s).second, 400);
                v["options"].append(s);
            }
            if (k != "poll")
            {
                v["result"] = pick(int(list.size()));
                v["title"] = v["options"][v["result"].asInt()];
                if (k == "truth")
                {
                    auto mode = text(b["mode"], 20);
                    check(among(mode, {"真心话", "大冒险"}), 400);
                    v["mode"] = mode;
                }
            }
        }
        if (among(k, {"dice", "wheel", "truth", "draw"}))
        {
            v["players"][me] = true;
            play(false);
        }
        dao.save(k, ref, now, encode(v));
        out["item"] = view(dao.load("kind=? AND ref_key=?", {k, ref})[0]);
    }
    void interact(const string &op)
    {
        auto rows = dao.load("id=? AND kind IN ('poll','chain','notice','draw') FOR UPDATE",
                             {to_string(number(b["id"]))});
        check(!rows.empty(), 404);
        auto &row = rows[0];
        auto k = row.kind;
        auto v = parse(row.payload);
        check(!view(row, true)["ended"].asBool(), 409);
        if (op == "close")
        {
            check(k != "notice" && (admin || v["owner"] == me));
            v["closed"] = true;
        }
        else if (op == "ack" && k == "notice")
            v["read"][me] = true;
        else if (op == "remind" && k == "notice")
        {
            check(admin);
            check(now - v["remind"].asInt64() >= 60000, 429);
            v["remind"] = Json::Int64(now);
        }
        else if (op == "vote" && k == "poll")
        {
            auto &a = b["choices"];
            check(a.isArray() && a.size() >= 1 && a.size() <= v["options"].size() &&
                      (a.size() == 1 || v["multi"].asBool()),
                  400);
            std::set<Number> seen;
            for (auto &i : a)
                check(seen.insert(number(i, 0, v["options"].size() - 1)).second, 400);
            v["votes"][me] = a;
        }
        else if (op == "join" && k == "chain")
        {
            auto note = text(b["note"], 240, true);
            V list = array();
            bool found = false;
            for (auto entry : v["entries"])
            {
                if (entry["user"] == me)
                {
                    found = true;
                    if (note.empty())
                        continue;
                    entry["note"] = note;
                }
                list.append(entry);
            }
            if (!found && !note.empty())
            {
                V entry;
                entry["user"] = me;
                entry["note"] = note;
                list.append(entry);
            }
            v["entries"] = list;
        }
        else if (op == "guess" && k == "draw")
        {
            check(v["owner"] != me);
            auto answer = text(b["guess"], 60);
            check(now - v["tries"][me].asInt64() >= 1500, 429);
            v["tries"][me] = Json::Int64(now);
            v["players"][me] = true;
            v["last"] = answer;
            v["player"] = me;
            if (answer == v["word"].asString())
            {
                v["winner"] = me;
                v["closed"] = true;
                play(true);
            }
        }
        else
            throw 400;
        row.payload = encode(v);
        dao.save(k, row.ref, op == "ack" ? row.changed : now, row.payload);
        out["item"] = view(row);
    }
    std::map<string, string> memberDisplayNames()
    {
        std::map<string, string> names;
        read(db,
             "SELECT m.userId,COALESCE(NULLIF(m.groupNickName,''),NULLIF(u.nickName,''),m.userId) "
             "FROM groupMember m LEFT JOIN userinfo u ON u.userName=m.userId WHERE m.groupId=?",
             {g}, [&](Row &r) { names[col(r, 1)] = col(r, 2); });
        return names;
    }
    V templateView(const CircleModel &row, const std::map<string, string> &names)
    {
        auto v = parse(row.payload);
        string owner = v["owner"].isString() ? v["owner"].asString() : "";
        auto it = names.find(owner);
        V item;
        item["id"] = Json::Int64(row.id);
        item["kind"] = v["kind"];
        if (v.isMember("mode"))
            item["mode"] = v["mode"];
        item["name"] = v["name"];
        item["options"] = v["options"];
        item["owner"] = owner;
        item["ownerName"] = (it != names.end() && !it->second.empty()) ? it->second : owner;
        item["mine"] = owner == me;
        item["canDelete"] = owner == me || admin;
        item["at"] = v["at"];
        return item;
    }
    void templateList()
    {
        auto k = text(b["kind"], 10);
        check(among(k, {"wheel", "truth"}), 400);
        string filterMode = b.isMember("mode") ? text(b["mode"], 20, true) : "";
        if (!filterMode.empty())
        {
            check(k == "truth" && among(filterMode, {"真心话", "大冒险"}), 400);
        }
        auto names = memberDisplayNames();
        out["templates"] = array();
        for (auto &row : dao.load("kind='tpl' ORDER BY changed DESC,id DESC LIMIT 80", {}))
        {
            auto v = parse(row.payload);
            if (v["kind"].asString() != k)
                continue;
            if (!filterMode.empty() && v["mode"].asString() != filterMode)
                continue;
            out["templates"].append(templateView(row, names));
        }
    }
    void templateSave()
    {
        auto k = text(b["kind"], 10);
        check(among(k, {"wheel", "truth"}), 400);
        auto name = text(b["name"], 96);
        auto &list = b["options"];
        check(list.isArray() && list.size() >= 2 && list.size() <= 12, 400);
        V opts = array();
        std::set<string> unique;
        for (auto &item : list)
        {
            auto s = text(item, 180);
            check(unique.insert(s).second, 400);
            opts.append(s);
        }
        string mode;
        if (k == "truth")
        {
            mode = text(b["mode"], 20);
            check(among(mode, {"真心话", "大冒险"}), 400);
        }
        auto names = memberDisplayNames();
        if (b.isMember("id") && !b["id"].isNull())
        {
            auto id = number(b["id"]);
            auto rows = dao.load("id=? AND kind='tpl' FOR UPDATE", {to_string(id)});
            check(!rows.empty(), 404);
            auto v = parse(rows[0].payload);
            check(v["kind"].asString() == k, 400);
            check(v["owner"].asString() == me || admin, 403);
            v["name"] = name;
            v["options"] = opts;
            if (k == "truth")
                v["mode"] = mode;
            v["at"] = Json::Int64(now);
            rows[0].payload = encode(v);
            rows[0].changed = now;
            dao.save("tpl", rows[0].ref, now, rows[0].payload);
            out["template"] = templateView(rows[0], names);
            return;
        }
        int existingCount = 0;
        for (auto &row : dao.load("kind='tpl'", {}))
        {
            if (parse(row.payload)["kind"].asString() == k)
                existingCount++;
        }
        check(existingCount < 30, 409);
        V v;
        v["kind"] = k;
        if (k == "truth")
            v["mode"] = mode;
        v["name"] = name;
        v["options"] = opts;
        v["owner"] = me;
        v["at"] = Json::Int64(now);
        string ref = k + ":" + to_string(now) + ":" + to_string(pick(1000000));
        if (!dao.load("kind='tpl' AND ref_key=?", {ref}).empty())
            ref += ":" + to_string(pick(1000000));
        dao.save("tpl", ref, now, encode(v));
        auto savedRows = dao.load("kind='tpl' AND ref_key=?", {ref});
        check(!savedRows.empty(), 503);
        out["template"] = templateView(savedRows[0], names);
    }
    void templateDelete()
    {
        auto id = number(b["id"]);
        auto rows = dao.load("id=? AND kind='tpl' FOR UPDATE", {to_string(id)});
        check(!rows.empty(), 404);
        auto v = parse(rows[0].payload);
        check(v["owner"].asString() == me || admin, 403);
        dao.drop("tpl", rows[0].ref);
        out["deleted"] = Json::Int64(id);
    }
    V run()
    {
        auto op = text(b["op"], 18);
        check(!me.empty());
        const bool change = among(op, {"react", "mark", "create", "sign", "close", "vote", "join", "guess", "ack",
                                       "remind", "tpl_save", "tpl_del"});
        if (g != "0")
        {
            if (change)
                check(!one(db, "SELECT groupId FROM groupChat WHERE groupId=? AND isActive=1 FOR UPDATE", {g})
                           .empty());
            status();
            check(!change || !muted || op == "ack" || op == "sign");
        }
        else
            check(op == "react" || op == "sync", 400);
        if (op == "sync" || op == "react")
        {
            reactions(op == "react");
            if (g != "0" && op == "sync")
            {
                marks("pin");
                auto latest = dao.load(
                    "kind IN ('poll','chain','notice','draw','wheel','dice','truth') ORDER BY id DESC LIMIT 1",
                    {});
                if (!latest.empty())
                    out["last"] = view(latest[0], true);
                for (auto &row : dao.load("kind='notice' ORDER BY changed DESC LIMIT 10", {}))
                {
                    auto a = view(row, true);
                    if (!a["ack"].asBool())
                    {
                        out["notice"] = a;
                        break;
                    }
                }
            }
        }
        else if (op == "search")
            search();
        else if (op == "rank" || op == "sign")
        {
            if (op == "sign")
                attendance(true);
            ranks();
        }
        else if (op == "mark")
            mark(text(b["kind"], 8));
        else if (op == "marks")
        {
            marks("pin");
            marks("star");
        }
        else if (op == "create")
            create(text(b["kind"], 10));
        else if (op == "games")
            gameHistory();
        else if (op == "tpl_list")
            templateList();
        else if (op == "tpl_save")
            templateSave();
        else if (op == "tpl_del")
            templateDelete();
        else if (op == "feed")
        {
            string k = text(b["kind"], 10);
            check(among(k, {"poll", "chain", "notice", "dice", "wheel", "truth", "draw"}), 400);
            string filter = "kind=?";
            Args args{k};
            if (b.isMember("before"))
            {
                filter += " AND id<?";
                args.push_back(to_string(number(b["before"])));
            }
            out["items"] = array();
            for (auto &row : dao.load(filter + " ORDER BY id DESC LIMIT 12", args))
                out["items"].append(view(row, true));
        }
        else if (op == "item")
        {
            auto rows = dao.load("id=? AND kind IN ('poll','chain','notice','draw','dice','wheel','truth')",
                                 {to_string(number(b["id"]))});
            check(!rows.empty(), 404);
            out["item"] = view(rows[0]);
        }
        else
            interact(op);
        out["code"] = 100;
        out["now"] = Json::Int64(now);
        return out;
    }
};
} // namespace
V CircleService::handle(const V &b, const string &actor)
{
    check(b.isObject(), 400);
    auto g = b.isMember("group") ? to_string(number(b["group"])) : "0";
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Room room{*db, b, actor, g, clockMs(*db)};
    auto out = room.run();
    db->commit();
    return out;
}
} // namespace circle
