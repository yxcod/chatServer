#include "FlashService.h"
#include "ChatManageController.h"
#include "DatabaseConnectionPool.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <map>
#include <memory>
#include <mutex>
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <random>
#include <set>
#include <sstream>
#include <utility>
#include <vector>
namespace flash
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
constexpr Number minute = 60000, day = 1440 * minute;
string hex(const unsigned char *p, unsigned n)
{
    const char *alphabet = "0123456789abcdef";
    string result;
    for (unsigned i = 0; i < n; i++)
    {
        result += alphabet[p[i] >> 4];
        result += alphabet[p[i] & 15];
    }
    return result;
}
string randomKey()
{
    unsigned char p[32];
    check(RAND_bytes(p, sizeof p) == 1, 503);
    return hex(p, sizeof p);
}
string sign(const string &key, const string &data)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned len = 0;
    check(HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
               reinterpret_cast<const unsigned char *>(data.data()), data.size(), digest, &len) != nullptr,
          503);
    return hex(digest, len);
}
bool same(const string &a, const string &b)
{
    return !a.empty() && a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}
string token(const V &v, size_t n = 32)
{
    auto s = text(v, n);
    check(s.size() == n && s.find_first_not_of("0123456789abcdef") == string::npos, 400);
    return s;
}
void rate(const string &key, int limit, int seconds)
{
    using Clock = std::chrono::steady_clock;
    static std::mutex lock;
    static std::map<string, std::pair<Clock::time_point, int>> limits;
    std::lock_guard<std::mutex> guard(lock);
    auto now = Clock::now();
    if (limits.size() > 10000)
    {
        for (auto it = limits.begin(); it != limits.end();)
            if (it->second.first <= now)
                it = limits.erase(it);
            else
                ++it;
        check(limits.size() <= 10000, 429);
    }
    auto &entry = limits[key];
    if (entry.first <= now)
        entry = {now + std::chrono::seconds(seconds), 0};
    check(++entry.second <= limit, 429);
}
struct Dao
{
    Db &db;
    std::vector<RoomModel> rooms(const string &filter, const Args &args)
    {
        std::vector<RoomModel> out;
        read(db, "SELECT id,creator,state,created,expires,pin,meta FROM qx_flash_room WHERE " + filter, args,
             [&](Row &row) {
                 out.push_back({row.getInt64(1), col(row, 2), col(row, 3), row.getInt64(4), row.getInt64(5),
                                col(row, 6), parse(col(row, 7))});
             });
        return out;
    }
    void save(RoomModel &m)
    {
        if (!m.id)
        {
            write(db, "INSERT INTO qx_flash_room(creator,state,created,expires,pin,meta) VALUES(?,?,?,?,?,?)",
                  {m.creator, m.state, to_string(m.created), to_string(m.expires), m.pin, encode(m.meta)});
            m.id = std::stoll(one(db, "SELECT LAST_INSERT_ID()"));
            check(m.id >= 10000000 && m.id <= 2147483647 &&
                      one(db, "SELECT groupId FROM groupChat WHERE groupId=?", {to_string(m.id)}).empty(),
                  409);
        }
        else
            write(db, "UPDATE qx_flash_room SET state=?,expires=?,pin=?,meta=? WHERE id=?",
                  {m.state, to_string(m.expires), m.pin, encode(m.meta), to_string(m.id)});
    }
    void link(const LinkModel &link)
    {
        write(db, "INSERT INTO qx_flash_link(room,account) VALUES(?,?)", {to_string(link.room), link.account});
    }
    void store(const HistoryModel &h)
    {
        Args ids{to_string(h.room), h.key, to_string(h.part)};
        if (one(db, "SELECT 1 FROM qx_flash_history WHERE room=? AND event_key=? AND part=?", ids).empty())
            write(db, "INSERT INTO qx_flash_history(room,event_key,part,sent,packet) VALUES(?,?,?,?,?)",
                  {ids[0], ids[1], ids[2], to_string(h.sent), h.packet});
    }
    std::vector<HistoryModel> history(Number rid, int part, const string &key, Number sent)
    {
        std::vector<HistoryModel> result;
        string sql = "SELECT event_key,part,sent,packet FROM qx_flash_history WHERE room=? AND part=? ";
        Args args{to_string(rid), to_string(part)};
        if (part)
        {
            sql += "AND event_key=?";
            args.push_back(key);
        }
        else
        {
            sql += "AND (sent<? OR (sent=? AND event_key<?)) ORDER BY sent DESC,event_key DESC LIMIT 30";
            args.insert(args.end(), {to_string(sent), to_string(sent), key});
        }
        read(db, sql, args, [&](Row &r) {
            result.push_back({rid, col(r, 1), static_cast<int>(r.getInt64(2)), r.getInt64(3), col(r, 4)});
        });
        return result;
    }
};
bool active(const RoomModel &m, const string &user)
{
    return m.meta["members"].isMember(user);
}
void closeRoom(RoomModel &m, Number now)
{
    m.state = "closed";
    m.expires = now;
    m.pin.clear();
    V clean;
    clean["name"] = m.meta["name"];
    clean["owner"] = m.meta["owner"];
    m.meta = clean;
}
V present(const RoomModel &m, const string &actor, Number now)
{
    V v;
    v["id"] = Json::Int64(m.id);
    v["name"] = m.meta["name"];
    v["owner"] = m.meta["owner"];
    v["expires"] = Json::Int64(m.expires);
    v["created"] = Json::Int64(m.created);
    bool expired = m.expires <= now && m.state != "formal";
    v["state"] = expired ? "closed" : m.state;
    if (!active(m, actor))
    {
        if (!expired && m.state != "closed")
            v["state"] = "left";
        return v;
    }
    if (expired)
        return v;
    v["members"] = m.meta["members"];
    v["asking"] = m.meta["asking"].asBool();
    if (m.state == "lobby")
        v["pin"] = m.pin;
    if (m.state == "formal" && !m.meta["members"][actor]["yes"].asBool())
        v["state"] = m.expires > now ? "pending" : "closed";
    return v;
}
struct Session
{
    Dao dao;
    const V &b;
    string me;
    Number now;
    V out = object(), event = object();
    std::set<string> targets;
    Db &db()
    {
        return dao.db;
    }
    void notify(const RoomModel &m)
    {
        for (auto &s : m.meta["members"].getMemberNames())
            targets.insert(s);
        event["type"] = "flashChanged";
    }
    void add(RoomModel &m, string user, bool friendOnly)
    {
        if (active(m, user))
            return;
        check(!m.meta["removed"].isMember(user));
        check(m.meta["members"].size() < 100, 409);
        if (friendOnly)
            check(!one(db(),
                       "SELECT 1 FROM friendrelation WHERE status=1 AND ((fromUserId=? AND toUserId=?) OR "
                       "(fromUserId=? AND toUserId=?)) LIMIT 1",
                       {me, user, user, me})
                       .empty());
        string host = m.meta["owner"].asString();
        if (user != host)
            check(one(db(),
                      "SELECT 1 FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) OR "
                      "(blockerUserName=? AND blockedUserName=?) LIMIT 1",
                      {user, host, host, user})
                      .empty());
        V p;
        read(db(),
             "SELECT l.userAccount,COALESCE(u.nickName,''),COALESCE(u.avatar,'') FROM login l LEFT JOIN "
             "userinfo u ON u.userName=l.userAccount WHERE l.userAccount=? AND l.isBan=0",
             {user}, [&](Row &row) {
                 check(col(row, 1) == user);
                 p["name"] = col(row, 2);
                 p["avatar"] = col(row, 3);
             });
        check(!p.isNull());
        p["since"] = Json::Int64(now);
        p["yes"] = false;
        m.meta["members"][user] = p;
        if (m.id)
            dao.link({m.id, user});
    }
    void friends(RoomModel &m)
    {
        check(b["users"].isArray() && b["users"].size() > 0 && b["users"].size() < 100, 400);
        for (auto &value : b["users"])
            add(m, text(value, 96), true);
    }
    void finish(RoomModel &m)
    {
        dao.save(m);
        notify(m);
        out["room"] = present(m, me, now);
    }
    void create()
    {
        bool face = b.isMember("pin");
        string pin;
        double lat = 0, lon = 0;
        if (face)
        {
            rate("pin:" + me, 10, 60);
            pin = text(b["pin"], 4);
            check(pin.size() == 4 && pin.find_first_not_of("0123456789") == string::npos, 400);
            check(b["lat"].isNumeric() && b["lon"].isNumeric(), 400);
            lat = b["lat"].asDouble();
            lon = b["lon"].asDouble();
            check(std::abs(lat) <= 90 && std::abs(lon) <= 180, 400);
            // Lock the pin range, including the empty range, before creating a lobby.
            auto matches = dao.rooms("pin=? AND state='lobby' AND expires>? ORDER BY id FOR UPDATE",
                                     {pin, to_string(now)});
            RoomModel *nearest = nullptr;
            double best = 100.0;
            for (auto &m : matches)
            {
                double x = (lon - m.meta["lon"].asDouble()) * std::cos(lat * 0.01745329252),
                       y = lat - m.meta["lat"].asDouble();
                const auto distance = std::hypot(x, y) * 111320;
                if (distance <= best && (!nearest || distance < best))
                {
                    best = distance;
                    nearest = &m;
                }
            }
            if (nearest)
            {
                add(*nearest, me, false);
                finish(*nearest);
                return;
            }
        }
        check(!one(db(), "SELECT userAccount FROM login WHERE userAccount=? AND isBan=0 FOR UPDATE", {me})
                   .empty());
        check(std::stoll(one(db(), "SELECT COUNT(*) FROM qx_flash_room WHERE creator=? AND created>?",
                             {me, to_string(now - day)})) < 10,
              429);
        check(std::stoll(one(db(),
                             "SELECT COUNT(*) FROM qx_flash_room WHERE creator=? AND state IN ('lobby','live') "
                             "AND expires>?",
                             {me, to_string(now)})) < 5,
              429);
        RoomModel m;
        m.creator = me;
        m.created = now;
        m.state = face ? "lobby" : "live";
        m.pin = pin;
        m.expires = now + (face ? 5 * minute : day);
        m.meta["owner"] = me;
        m.meta["name"] = face ? "面对面闪聊" : text(b["name"], 72);
        m.meta["key"] = randomKey();
        if (face)
        {
            m.meta["lat"] = std::round(lat * 100000) / 100000;
            m.meta["lon"] = std::round(lon * 100000) / 100000;
        }
        add(m, me, false);
        if (!face)
        {
            friends(m);
            check(m.meta["members"].size() >= 2, 400);
        }
        finish(m);
        for (auto &user : m.meta["members"].getMemberNames())
            dao.link({m.id, user});
    }
    void formalMember(const RoomModel &m, const string &user)
    {
        write(db(),
              "INSERT INTO "
              "groupMember(groupId,userId,role,joinTime,quitTime,isQuit,groupNickName,isMuted,mutedBy,mutedAt) "
              "VALUES(?,?,?,?,0,0,?,0,'',0)",
              {to_string(m.id), user, user == m.meta["owner"].asString() ? "2" : "0", to_string(now),
               m.meta["members"][user]["name"].asString()});
    }
    void promote(RoomModel &m)
    {
        const string id = to_string(m.id), at = to_string(now);
        check(m.meta["asking"].asBool(), 409);
        write(db(),
              "INSERT INTO "
              "groupChat(groupId,groupName,groupAvatar,creatorId,description,maxMembers,isActive,createdAt,"
              "updatedAt) VALUES(?,?,'head.jpg',?,'',200,1,?,?)",
              {id, m.meta["name"].asString(), me, at, at});
        string list;
        int count = 0;
        for (auto &user : m.meta["members"].getMemberNames())
        {
            if (!m.meta["members"][user]["yes"].asBool())
                continue;
            formalMember(m, user);
            count++;
            if (!list.empty())
                list += "_";
            list += user;
        }
        check(count >= 2, 409);
        string body = "闪聊群已转为正式群聊，原记录见「闪聊记录」";
        write(db(),
              "INSERT INTO "
              "groupMessage(groupId,senderId,msgType,msgContent,extendInfo,fileSize,sendTime,isDeleted,isRead) "
              "VALUES(?,?,1,?,'{}',0,?,0,1)",
              {id, me, body, at});
        write(db(),
              "INSERT INTO groupConversations(groupId,updateTime,lastSenderId,lastMsg,validList,msgType) "
              "VALUES(?,?,?,?,?,0)",
              {id, at, me, body, list});
        m.state = "formal";
        m.meta["promoted"] = Json::Int64(now);
        m.meta.removeMember("invite");
        m.meta.removeMember("asking");
    }
    void send(RoomModel &m)
    {
        rate("send:" + me, 80, 1);
        V msg;
        auto id = token(b["nonce"]);
        auto key = m.meta["key"].asString();
        msg["room"] = Json::Int64(m.id);
        msg["sender"] = me;
        msg["at"] = Json::Int64(now);
        msg["key"] = sign(key, me + "." + id);
        int part = static_cast<int>(number(b["part"], 0, 256));
        msg["part"] = part;
        if (part)
        {
            auto data = text(b["data"], 49152);
            check(data.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") ==
                      string::npos,
                  400);
            msg["data"] = data;
        }
        else
        {
            auto kind = text(b["kind"], 12);
            msg["kind"] = kind;
            if (kind == "text")
            {
                msg["body"] = text(b["body"], 6000);
                if (b.isMember("mention"))
                {
                    auto peer = text(b["mention"], 96);
                    check(active(m, peer), 400);
                    msg["mention"] = peer;
                }
            }
            else if (kind == "reaction" || kind == "recall")
            {
                msg["ref"] = token(b["ref"], 64);
                if (kind == "reaction")
                    msg["body"] = text(b["body"], 24, true);
                else
                {
                    auto proof = text(b["proof"], 20000);
                    check(same(sign(key, proof), text(b["proofMac"], 64)));
                    auto src = parse(proof);
                    check(src["sender"] == me && src["key"] == msg["ref"] && src["part"] == 0 &&
                          now - src["at"].asInt64() <= 2 * minute);
                }
            }
            else
            {
                check(among(kind, {"image", "file", "video", "audio"}), 400);
                msg["body"] = text(b["body"], 256);
                msg["digest"] = token(b["digest"], 64);
                msg["size"] = Json::Int64(number(b["size"], 1, 256 * 36864));
            }
        }
        // No receipt table, offline queue, push previews or media writes.
        // A device returns this exact authenticated packet only after promotion.
        auto raw = encode(msg);
        event["type"] = "flashPacket";
        event["raw"] = raw;
        event["mac"] = sign(key, raw);
        for (auto &user : m.meta["members"].getMemberNames())
            if (user != me)
                targets.insert(user);
        out["packet"] = event;
    }
    void archive(RoomModel &m, const string &op)
    {
        auto id = to_string(m.id);
        check(!one(db(),
                   "SELECT gm.userId FROM groupMember gm JOIN groupChat gc ON gc.groupId=gm.groupId WHERE "
                   "gm.groupId=? AND gm.userId=? AND gm.isQuit=0 AND gc.isActive=1 FOR SHARE",
                   {id, me})
                   .empty());
        check(m.meta["members"][me]["yes"].asBool());
        if (op == "import")
        {
            auto raw = text(b["raw"], 55000);
            check(same(sign(m.meta["key"].asString(), raw), text(b["mac"], 64)));
            auto msg = parse(raw);
            auto at = number(msg["at"]);
            check(number(msg["room"]) == m.id && at <= m.meta["promoted"].asInt64() &&
                  at >= m.meta["members"][me]["since"].asInt64());
            dao.store({m.id, token(msg["key"], 64), static_cast<int>(number(msg["part"], 0, 256)), at, raw});
        }
        else
        {
            int part = static_cast<int>(number(b["part"], 0, 256));
            auto key = b.isMember("key") ? token(b["key"], 64) : "";
            Number before = b.isMember("before") ? number(b["before"]) : now + 1;
            out["rows"] = array();
            for (auto &h : dao.history(m.id, part, key, before))
            {
                if (h.sent < m.meta["members"][me]["since"].asInt64())
                    break;
                out["rows"].append(parse(h.packet));
            }
        }
    }
    void run()
    {
        string op = text(b["op"], 16);
        if (op == "create")
        {
            create();
            return;
        }
        if (op == "list")
        {
            out["rooms"] = array();
            for (auto &m : dao.rooms("id IN (SELECT room FROM qx_flash_link WHERE account=?) AND "
                                     "(state='formal' OR expires>?) ORDER BY id DESC",
                                     {me, to_string(now - day)}))
            {
                auto v = present(m, me, now);
                if (v["state"] == "formal" &&
                    one(db(), "SELECT 1 FROM groupMember WHERE groupId=? AND userId=? AND isQuit=0",
                        {to_string(m.id), me})
                        .empty())
                {
                    v["state"] = "left";
                    v.removeMember("members");
                }
                out["rooms"].append(v);
            }
            return;
        }
        auto id = to_string(number(b["id"]));
        auto rows = dao.rooms("id=? FOR UPDATE", {id});
        check(!rows.empty(), 404);
        auto &m = rows.front();
        now = clockMs(db());
        bool owner = m.meta["owner"] == me;
        if (op == "status")
        {
            check(!one(db(), "SELECT 1 FROM qx_flash_link WHERE room=? AND account=?", {id, me}).empty());
            if (m.state == "formal" && active(m, me) && m.meta["members"][me]["yes"].asBool())
                check(
                    !one(db(), "SELECT 1 FROM groupMember WHERE groupId=? AND userId=? AND isQuit=0", {id, me})
                         .empty());
            out["room"] = present(m, me, now);
            return;
        }
        if (m.state == "formal")
        {
            check(active(m, me));
            if (op == "leave" && !m.meta["members"][me]["yes"].asBool())
            {
                m.meta["members"].removeMember(me);
                targets.insert(me);
                finish(m);
                return;
            }
            if (op == "accept")
            {
                check(m.expires > now && !m.meta["members"][me]["yes"].asBool(), 409);
                check(!one(db(), "SELECT 1 FROM groupChat WHERE groupId=? AND isActive=1 FOR UPDATE", {id})
                           .empty());
                check(std::stoll(one(db(), "SELECT COUNT(*) FROM groupMember WHERE groupId=? AND isQuit=0",
                                     {id})) < 200,
                      409);
                formalMember(m, me);
                m.meta["members"][me]["yes"] = true;
                finish(m);
                return;
            }
            check(op == "import" || op == "history", 409);
            archive(m, op);
            return;
        }
        check(m.expires > now && m.state != "closed", 410);
        if (op == "join")
        {
            rate("qr:" + me, 10, 60);
            check(m.meta["valid"].asInt64() > now && same(m.meta["invite"].asString(), token(b["ticket"], 64)));
            add(m, me, false);
            finish(m);
            return;
        }
        check(active(m, me));
        if (op == "ticket")
        {
            check(owner);
            m.meta["invite"] = randomKey();
            m.meta["valid"] = Json::Int64((std::min)(now + 10 * minute, m.expires));
            out["ticket"] = m.meta["invite"];
            out["valid"] = m.meta["valid"];
            dao.save(m);
            return;
        }
        if (op == "kick" || op == "leave")
        {
            auto user = op == "kick" ? text(b["user"], 96) : me;
            check((op == "leave" || owner) && active(m, user) && user != m.meta["owner"].asString());
            m.meta["members"].removeMember(user);
            m.meta["removed"][user] = true;
            targets.insert(user);
        }
        else if (op == "close")
        {
            check(owner);
            notify(m);
            closeRoom(m, now);
        }
        else if (op == "start")
        {
            check(owner && m.state == "lobby" && m.meta["members"].size() >= 2, 409);
            m.pin.clear();
            m.state = "live";
            m.expires = now + day;
            for (auto &s : {"lat", "lon", "invite", "valid"})
                m.meta.removeMember(s);
        }
        else
        {
            check(m.state == "live", 409);
            if (op == "send")
            {
                send(m);
                return;
            }
            if (op == "invite")
            {
                friends(m);
            }
            else if (op == "rename")
            {
                check(owner);
                m.meta["name"] = text(b["name"], 72);
            }
            else if (op == "transfer")
            {
                auto user = text(b["user"], 96);
                check(owner && active(m, user) && user != me);
                m.meta["owner"] = user;
                m.meta.removeMember("invite");
                m.meta.removeMember("asking");
            }
            else if (op == "ask")
            {
                check(owner && !m.meta["asking"].asBool(), 409);
                m.meta["asking"] = true;
                for (auto &u : m.meta["members"].getMemberNames())
                    m.meta["members"][u]["yes"] = u == me;
            }
            else if (op == "accept")
            {
                check(m.meta["asking"].asBool());
                m.meta["members"][me]["yes"] = true;
            }
            else if (op == "promote")
            {
                check(owner);
                promote(m);
            }
            else
                throw 400;
        }
        finish(m);
    }
};
} // namespace
V Service::handle(const V &b, const string &actor)
{
    check(b.isObject() && !actor.empty());
    // Serialise the first two arrivals even when MySQL has no lobby row
    // to lock yet. Other rooms and all online message transfers stay independent.
    static std::mutex lobbyLocks[64];
    std::unique_lock<std::mutex> lobby;
    if (b["op"] == "create" && b.isMember("pin"))
    {
        const auto code = text(b["pin"], 4);
        lobby = std::unique_lock<std::mutex>(lobbyLocks[std::hash<string>{}(code) % 64]);
    }
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Session s{{*db}, b, actor, clockMs(*db)};
    s.run();
    db->commit();
    if (lobby.owns_lock())
        lobby.unlock();
    for (auto &user : s.targets)
        ChatWSServer::notifySparkEvent(user, s.event);
    s.out["code"] = 100;
    s.out["now"] = Json::Int64(s.now);
    return s.out;
}
void Service::collect()
{
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Dao dao{*db};
    auto now = clockMs(*db);
    std::set<string> users;
    for (auto &m : dao.rooms("state IN ('live','lobby') AND expires<=? LIMIT 100 FOR UPDATE", {to_string(now)}))
    {
        for (auto &u : m.meta["members"].getMemberNames())
            users.insert(u);
        closeRoom(m, m.expires);
        dao.save(m);
    }
    write(*db, "DELETE FROM qx_flash_room WHERE state='closed' AND expires<?", {to_string(now - day)});
    write(*db,
          "DELETE FROM qx_flash_room WHERE state='formal' AND NOT EXISTS (SELECT 1 FROM groupChat WHERE "
          "groupChat.groupId=qx_flash_room.id)",
          {});
    db->commit();
    V hint;
    hint["type"] = "flashChanged";
    for (auto &user : users)
        ChatWSServer::notifySparkEvent(user, hint);
}
} // namespace flash
