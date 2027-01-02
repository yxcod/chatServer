#include "SquareService.h"
#include "SquareModel.h"
#include "DatabaseConnectionPool.h"
#include "JPushService.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <memory>
#include <algorithm>
#include <sstream>
#include <cmath>
#include <set>
#include <map>
#include <vector>

namespace square
{
namespace
{
using namespace std;
using V = Json::Value;
using N = int64_t;
constexpr N chunkBytes = 384 * 1024;
constexpr N imageParts = 24 * 1024 * 1024 / chunkBytes;
constexpr N videoParts = 150 * 1024 * 1024 / chunkBytes;
constexpr N dailyParts = 512;
using Args = vector<string>;
using Row = sql::ResultSet;
void check(bool ok, int code = 400)
{
    if (!ok)
        throw code;
}
string col(Row &r, int i)
{
    return r.getString(i).asStdString();
}
string encode(const V &v)
{
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    w["emitUTF8"] = true;
    return Json::writeString(w, v);
}
V parse(const string &s)
{
    V v;
    istringstream in(s);
    in >> v;
    return v;
}
string text(const V &b, const string &k, size_t maxLen = 128)
{
    if (!b.isMember(k))
        return {};
    check(b[k].isString());
    auto s = b[k].asString();
    check(s.size() <= maxLen && s.find('\0') == string::npos);
    return s;
}
N num(const V &b, const string &k, N fallback = 0)
{
    if (!b.isMember(k))
        return fallback;
    check(b[k].isInt64() && b[k].asInt64() >= 0);
    return b[k].asInt64();
}
V arr()
{
    return V(Json::arrayValue);
}
bool has(const V &a, const string &v)
{
    for (auto &x : a)
        if (x == v)
            return true;
    return false;
}
struct Dao
{
    sql::Connection &db;
    auto prep(const string &q, const Args &a)
    {
        unique_ptr<sql::PreparedStatement> st(db.prepareStatement(q));
        unsigned n = 0;
        for (auto &s : a)
            st->setString(++n, s);
        return st;
    }
    template <class F> void read(const string &q, const Args &a, F fn)
    {
        auto st = prep(q, a);
        unique_ptr<Row> rs(st->executeQuery());
        while (rs->next())
            fn(*rs);
    }
    int exec(const string &q, const Args &a = {})
    {
        return prep(q, a)->executeUpdate();
    }
    string one(const string &q, const Args &a = {})
    {
        string s;
        read(q, a, [&](Row &r) { s = col(r, 1); });
        return s;
    }
    N count(const string &q, const Args &a = {})
    {
        auto v = one(q, a);
        return v.empty() ? 0 : stoll(v);
    }
    vector<ItemModel> items(const string &where, const Args &a = {})
    {
        vector<ItemModel> out;
        read("SELECT id,kind,owner,parent,stamp,state,doc FROM qx_sq_item WHERE " + where, a, [&](Row &r) {
            out.push_back({r.getInt64(1), col(r, 2), col(r, 3), r.getInt64(4), r.getInt64(5), int(r.getInt64(6)),
                           col(r, 7)});
        });
        return out;
    }
    ItemModel item(N id, bool lock = false)
    {
        auto v = items(string("id=?") + (lock ? " FOR UPDATE" : ""), {to_string(id)});
        check(!v.empty(), 404);
        return v.front();
    }
    N add(const ItemModel &m)
    {
        exec("INSERT INTO qx_sq_item(kind,owner,parent,stamp,state,doc) VALUES(?,?,?,?,?,?)",
             {m.kind, m.owner, to_string(m.parent), to_string(m.stamp), to_string(m.state), m.doc});
        return count("SELECT LAST_INSERT_ID()");
    }
    string edge(string a, string k, string t)
    {
        return one("SELECT val FROM qx_sq_edge WHERE owner=? AND kind=? AND target=?", {a, k, t});
    }
    void put(const EdgeModel &e)
    {
        exec("DELETE FROM qx_sq_edge WHERE owner=? AND kind=? AND target=?", {e.owner, e.kind, e.target});
        if (!e.val.empty())
            exec("INSERT INTO qx_sq_edge(owner,kind,target,val,stamp) VALUES(?,?,?,?,?)",
                 {e.owner, e.kind, e.target, e.val, to_string(e.stamp)});
    }
};
V defaults()
{
    return parse(
        R"({"categories":["日常","游戏","摄影","美食","旅行","科技","宠物","音乐","运动","学习","影视","绘画","搞笑","情感","汽车"],"words":[],"featured":[],"hidden":[],"review":false,"daily":30,"images":9,"interest":15,"like":4,"save":10,"view":2,"reply":6,"forward":8,"fresh":24,"follow":12})");
}
namespace ledger
{
using Db = Dao;
using Number = N;
int write(Db &db, const string &q, const Args &a)
{
    return db.exec(q, a);
}
#include "PointPosting.inl"
} // namespace ledger
struct Session
{
    Dao dao;
    string me;
    bool admin;
    N now;
    V config;
    map<string, V> profiles;
    map<string, Args> deliveries;
    V prefs;
    string edge(string k, string t)
    {
        return dao.edge(me, k, t);
    }
    void put(string k, string t, string val)
    {
        dao.put({me, k, t, val, now});
    }
    void notify(string who, string type, N post, string from)
    {
        if (who.empty() || who == from || blocked(who, from))
            return;
        auto setting = dao.edge(who, "mute", type);
        if (!setting.empty())
            return;
        V n;
        n["type"] = type;
        n["from"] = from;
        if (!dao.one("SELECT id FROM qx_sq_item WHERE kind='notice' AND owner=? AND parent=? AND state=0 AND "
                     "doc=? LIMIT 1",
                     {who, to_string(post), encode(n)})
                 .empty())
            return;
        dao.add({0, "notice", who, post, now, 0, encode(n)});
        if ((type == "更新" && dao.edge(who, "follow", from) == "special") || !dao.edge(who, "push", type).empty())
            deliveries[type].push_back(who);
    }
    bool blocked(string a, string b)
    {
        if (a == b)
            return false;
        return !dao.one("SELECT owner FROM qx_sq_edge WHERE kind='block' AND ((owner=? AND target=?) OR (owner=? "
                        "AND target=?)) LIMIT 1",
                        {a, b, b, a})
                    .empty() ||
               !dao.one("SELECT blockerUserName FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) OR "
                        "(blockerUserName=? AND blockedUserName=?) LIMIT 1",
                        {a, b, b, a})
                    .empty();
    }
    V person(const string &who)
    {
        if (profiles.count(who))
            return profiles[who];
        V a;
        a["user"] = who;
        a["name"] = who;
        a["avatar"] = "";
        dao.read("SELECT COALESCE(nickName,''),COALESCE(avatar,'') FROM userinfo WHERE userName=?", {who},
                 [&](Row &r) {
                     if (!col(r, 1).empty())
                         a["name"] = col(r, 1);
                     a["avatar"] = col(r, 2);
                 });
        a["follow"] = edge("follow", who);
        a["verified"] = "";
        a["official"] = "";
        dao.read("SELECT kind,val FROM qx_sq_edge WHERE owner=? AND target='1' AND kind IN "
                 "('verified','profile','official')",
                 {who}, [&](Row &r) {
                     const auto kind = col(r, 1), value = col(r, 2);
                     if (kind == "profile")
                     {
                         auto style = parse(value);
                         a["bio"] = style["bio"];
                         a["cover"] = style["cover"];
                         a["fx"] = style["fx"];
                     }
                     else
                         a[kind] = value;
                 });
        if (a["fx"] != false)
        {
            dao.read("SELECT w.palette,w.frame,w.bubble FROM star_outfit w JOIN login l ON l.id=w.owner_id WHERE "
                     "l.userAccount=? AND l.isBan=0",
                     {who}, [&](Row &r) {
                         a["palette"] = int(r.getInt64(1));
                         a["frame"] = int(r.getInt64(2));
                         a["bubble"] = int(r.getInt64(3));
                     });
        }
        // Only approved public originals and distinct other supporters contribute.
        N posts = 0, fans = 0;
        dao.read("SELECT COUNT(DISTINCT p.id),COUNT(DISTINCT e.owner) FROM qx_sq_item p "
                 "LEFT JOIN qx_sq_edge e ON e.target=CAST(p.id AS CHAR) AND e.kind='like' AND e.owner<>p.owner "
                 "WHERE p.kind='post' AND p.owner=? AND p.state=0 AND p.parent=0 AND INSTR(p.doc,?)=0",
                 {who, "\"private\":true"}, [&](Row &r) {
                     posts = r.getInt64(1);
                     fans = r.getInt64(2);
                 });
        auto xp = (std::min)(posts, N(50)) * 3 + fans * 5;
        int level = 1;
        for (int step : {10, 40, 120, 300, 800})
            if (xp >= step)
                ++level;
        a["level"] = level;
        if (who == me)
            a["xp"] = Json::Int64(xp);
        return profiles[who] = a;
    }
    void safe(const string &v)
    {
        for (auto &w : config["words"])
            check(v.find(w.asString()) == string::npos, 422);
    }
    void allowed()
    {
        check(dao.edge(me, "ban", "1").empty(), 403);
    }
    void rate(const string &kind, N ms, int maxCount)
    {
        check(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE owner=? AND kind=? AND stamp>?",
                        {me, kind, to_string(now - ms)}) < maxCount,
              429);
    }
    bool visible(const ItemModel &m, const V &d)
    {
        if (m.kind != "post" || m.state != 0)
            return false;
        if (admin || me == m.owner)
            return true;
        if (blocked(me, m.owner) || (d["private"] == true && edge("follow", m.owner).empty()))
            return false;
        for (auto &t : d["tags"])
            if (has(config["hidden"], t.asString()))
                return false;
        return true;
    }
    V post(N id, bool lock = false)
    {
        auto m = dao.item(id, lock);
        auto d = parse(m.doc);
        check(visible(m, d), 404);
        d["id"] = Json::Int64(id);
        d["author"] = person(m.owner);
        d["stamp"] = Json::Int64(m.stamp);
        return d;
    }
    // Aggregate interactions in three queries per page, including the viewer's choices.
    map<string, V> counters;
    void preload(const Args &ids)
    {
        if (ids.empty())
            return;
        string slots;
        for (auto &id : ids)
        {
            slots += slots.empty() ? "?" : ",?";
            auto &d = counters[id];
            d["liked"] = "";
            d["saved"] = "";
            d["likes"] = 0;
            d["votes"] = V(Json::objectValue);
            d["comments"] = 0;
            d["shares"] = 0;
        }
        auto args = ids;
        args.push_back(me);
        dao.read("SELECT target,kind,val FROM qx_sq_edge WHERE target IN (" + slots +
                     ") AND owner=? AND kind IN ('like','save','vote')",
                 args, [&](Row &r) {
                     auto &d = counters[col(r, 1)];
                     auto kind = col(r, 2);
                     if (kind == "vote")
                         d["voted"] = parse(col(r, 3));
                     else
                         d[kind == "save" ? "saved" : "liked"] = col(r, 3);
                 });
        dao.read("SELECT target,kind,val,COUNT(*) FROM qx_sq_edge WHERE target IN (" + slots +
                     ") AND kind IN ('like','vote') GROUP BY target,kind,val",
                 ids, [&](Row &r) {
                     auto &d = counters[col(r, 1)];
                     int n = int(r.getInt64(4));
                     if (col(r, 2) == "like")
                         d["likes"] = d["likes"].asInt() + n;
                     else
                     {
                         auto votes = parse(col(r, 3));
                         for (auto &o : votes)
                         {
                             auto k = to_string(o.asInt());
                             d["votes"][k] = d["votes"][k].asInt() + n;
                         }
                     }
                 });
        dao.read("SELECT parent,kind,COUNT(*) FROM qx_sq_item WHERE parent IN (" + slots +
                     ") AND kind IN ('comment','post') AND state=0 GROUP BY parent,kind",
                 ids, [&](Row &r) {
                     counters[col(r, 1)][col(r, 2) == "post" ? "shares" : "comments"] = Json::Int64(r.getInt64(3));
                 });
    }
    void stats(V &d)
    {
        auto id = to_string(d["id"].asInt64());
        if (!counters.count(id))
            preload({id});
        for (auto &k : counters[id].getMemberNames())
            d[k] = counters[id][k];
        if (num(d, "source"))
        {
            try
            {
                auto src = post(num(d, "source"));
                if (src["allowShare"] == true)
                    d["original"] = src;
            }
            catch (int e)
            {
                if (e != 404)
                    throw;
            }
        }
    }
    void fanout(const ItemModel &m, const V &d)
    {
        Args users;
        dao.read("SELECT owner FROM qx_sq_edge WHERE kind='follow' AND target=? AND val<>'silent'", {m.owner},
                 [&](Row &r) { users.push_back(col(r, 1)); });
        for (auto &u : users)
            notify(u, "更新", m.id, m.owner);
        if (m.parent)
            notify(dao.item(m.parent).owner, "转载", m.id, m.owner);
        for (auto &u : d["mentions"])
            if (d["private"] != true || !dao.edge(u.asString(), "follow", m.owner).empty())
                notify(u.asString(), "提及", m.id, m.owner);
    }
    V strings(const V &v, int limit, size_t len)
    {
        V out = arr();
        if (v.isNull())
            return out;
        check(v.isArray() && v.size() <= unsigned(limit));
        for (auto &x : v)
        {
            check(x.isString() && !x.asString().empty() && x.asString().size() <= len);
            if (!has(out, x.asString()))
                out.append(x);
        }
        return out;
    }
    void attach(const V &list, N id, int limit)
    {
        check(list.isArray() && list.size() <= unsigned(limit));
        set<string> ids;
        for (auto &m : list)
        {
            auto key = text(m, "key", 64), type = text(m, "type", 10);
            auto parts = num(m, "parts");
            check(!key.empty() && ids.insert(key).second && parts > 0 &&
                  parts <= (type == "video" ? videoParts : imageParts) &&
                  (type == "image" || (type == "video" && list.size() == 1)));
            check(
                dao.count(
                    "SELECT COUNT(*) FROM qx_sq_chunk WHERE asset=? AND owner=? AND (post=0 OR post=?) AND part<?",
                    {key, me, to_string(id), to_string(parts)}) == parts,
                409);
            dao.exec("UPDATE qx_sq_chunk SET post=? WHERE asset=? AND owner=? AND post=0",
                     {to_string(id), key, me});
        }
    }
    V lastRun()
    {
        auto payload = dao.one("SELECT s.payload FROM bh_season s JOIN login l ON l.id=s.owner_id WHERE "
                               "l.userAccount=? AND l.isBan=0 AND s.banned=0",
                               {me});
        check(!payload.empty(), 404);
        auto season = parse(payload);
        V run;
        dao.read("SELECT r.stage,r.score,r.kills,r.seconds_played,r.progress,r.mode,r.created_ms FROM bh_run r "
                 "JOIN login l ON r.owner_id=l.id WHERE l.userAccount=? ORDER BY r.created_ms DESC LIMIT 1",
                 {me}, [&](Row &r) {
                     int i = 1;
                     for (auto field : {"stage", "score", "kills", "seconds", "progress", "mode", "at"})
                         run[field] = Json::Int64(r.getInt64(i++));
                 });
        check(!run.isNull(), 404);
        if (run["at"] == season["shareAt"])
            run["hero"] = season["shareHero"];
        return run;
    }

    V gifts()
    {
        V result = arr();
        int i = 0;
        for (auto name : {"鲜花", "咖啡", "钻石", "火箭", "星球", "皇冠"})
        {
            V gift;
            gift["name"] = name;
            gift["price"] = config["tipPrices"][i++];
            result.append(gift);
        }
        return result;
    }

    V reward(const V &b, N id, const string &target, const map<string, string> &accounts, V out)
    {
        const string from = accounts.at(me), to = accounts.at(target);
        const auto nonce = text(b, "nonce", 48);
        check(nonce.size() >= 20 &&
              nonce.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
                  string::npos);
        const string request = "sqo:" + nonce;
        const auto index = num(b, "gift", 99), price = num(b, "price");
        check(index < 6 && price > 0 && price <= 9999);
        const auto prior =
            dao.one("SELECT note FROM point_entry WHERE owner_id=? AND request_key=? FOR UPDATE", {from, request});
        const auto gift = gifts()[int(index)];
        const auto note =
            "星广场 · " + text(gift, "name") + " · 帖子 #" + to_string(id) + " · " + to_string(price) + " 星贝";
        if (!prior.empty())
        {
            check(prior == note, 409);
            out["repeated"] = true;
            return out;
        }
        check(config["tips"] == true && price == gift["price"].asInt(), 409);
        allowed();
        auto d = post(id, true);
        check(d["author"]["user"] == target && dao.edge(target, "ban", "1").empty(), 403);
        check(dao.count("SELECT COALESCE(SUM(-delta),0) FROM point_entry WHERE owner_id=? AND request_key LIKE "
                        "'sqo:%' AND created_ms>?",
                        {from, to_string(now - 86400000)}) +
                      price <=
                  num(config, "tipCap"),
              429);
        rate("tip", 60000, 10);
        check(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE owner=? AND kind='tip' AND parent=? AND stamp>?",
                        {me, to_string(id), to_string(now - 3000)}) == 0,
              429);
        V log;
        log["target"] = target;
        log["gift"] = gift["name"];
        log["price"] = Json::Int64(price);
        auto receipt = dao.add({0, "tip", me, id, now, 0, encode(log)});
        ledger::post(dao, from, "deduct", -int(price), "", request, note, now);
        ledger::post(dao, to, "grant", int(price), "", "sqi:" + to_string(receipt), note, now);
        if (dao.edge(target, "mute", "打赏").empty())
        {
            V n;
            n["type"] = "打赏";
            n["from"] = me;
            n["message"] =
                text(person(me), "name", 512) + " 送出" + text(gift, "name") + " · " + to_string(price) + " 星贝";
            dao.add({0, "notice", target, id, now, 0, encode(n)});
            if (!dao.edge(target, "push", "打赏").empty())
                deliveries["打赏"].push_back(target);
        }
        out["balance"] = Json::Int64(dao.count("SELECT balance FROM point_wallet WHERE owner_id=?", {from}));
        return out;
    }
    V run(const V &b)
    {
        check(!me.empty() && b.isObject(), 403);
        const auto op = text(b, "op", 32), target = text(b, "target"), kind = text(b, "kind", 24);
        const N id = num(b, "id");
        const auto key = to_string(id);
        // Acquire both login locks before opening the transaction's consistent read view.
        map<string, string> accounts;
        if (!admin && op == "tip")
        {
            check(!target.empty() && target != me && id > 0, 403);
            dao.read(
                "SELECT userAccount,id FROM login WHERE userAccount IN (?,?) AND isBan=0 ORDER BY id FOR UPDATE",
                {me, target}, [&](Row &r) { accounts[col(r, 1)] = col(r, 2); });
            check(accounts.count(me) && accounts.count(target) && accounts[me] != accounts[target], 403);
        }
        auto conf = dao.edge("", "config", "1");
        config = conf.empty() ? defaults() : parse(conf);
        if (!config.isMember("tipPrices"))
        {
            config["tips"] = true;
            config["tipCap"] = 2000;
            config["tipPrices"] = parse("[1,6,18,66,188,520]");
        }
        V out;
        out["code"] = 100;
        out["rows"] = arr();
        if (admin)
            return manage(b, op, id, kind, target, out);
        const auto uid = dao.one("SELECT userName FROM userinfo WHERE userName=?", {me});
        check(uid == me, 403);
        const auto pref = edge("prefs", "1");
        prefs = pref.empty() ? V(Json::objectValue) : parse(pref);
        if (op == "tip")
            return reward(b, id, target, accounts, out);
        if (op == "tipInfo")
        {
            auto d = post(id);
            check(d["author"]["user"] != me, 403);
            out["enabled"] = config["tips"];
            out["gifts"] = gifts();
            out["cap"] = config["tipCap"];
            out["balance"] = Json::Int64(dao.count(
                "SELECT w.balance FROM point_wallet w JOIN login l ON l.id=w.owner_id WHERE l.userAccount=?",
                {me}));
            return out;
        }
        if (op == "lastRun")
        {
            out["run"] = lastRun();
            return out;
        }
        if (op == "profile")
        {
            allowed();
            V profile;
            profile["bio"] = text(b, "bio", 360);
            safe(profile["bio"].asString());
            auto cover = num(b, "cover");
            check(cover < 4);
            profile["cover"] = int(cover);
            profile["fx"] = b["fx"] != false;
            put("profile", "1", encode(profile));
            return out;
        }
        if (op == "upload")
        {
            allowed();
            auto payload = text(b, "data", chunkBytes / 3 * 4);
            auto part = num(b, "part");
            // Older clients omit type and parts, and send at most 64 chunks.
            const auto type = text(b, "type", 10);
            check(type.empty() || type == "image" || type == "video");
            const auto limit = type == "video" ? videoParts : imageParts;
            const auto parts = num(b, "parts", limit);
            check(parts <= limit && part < parts);
            check(target.size() >= 20 && target.size() <= 64 && !payload.empty() && payload.size() % 4 == 0 &&
                  payload.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") ==
                      string::npos);

            if (part == 0)
                dao.exec("DELETE FROM qx_sq_chunk WHERE owner=? AND post=0 AND stamp<?",
                         {me, to_string(now - 86400000)});
            auto i = to_string(part);
            auto old = dao.one("SELECT owner FROM qx_sq_chunk WHERE asset=? AND part=? FOR UPDATE", {target, i});
            if (old.empty())
            {
                // Fail before sending a large attachment when the daily quota is already insufficient.
                const N needed = part == 0 && b.isMember("parts") ? parts : 1;
                check(dao.count("SELECT COUNT(*) FROM qx_sq_chunk WHERE owner=? AND stamp>?",
                                {me, to_string(now - 86400000)}) +
                              needed <=
                          dailyParts,
                      429);
                dao.exec("INSERT INTO qx_sq_chunk(asset,part,owner,post,stamp,payload) VALUES(?,?,?,0,?,?)",
                         {target, i, me, to_string(now), payload});
            }
            else
                check(old == me && dao.one("SELECT payload FROM qx_sq_chunk WHERE asset=? AND part=?",
                                           {target, i}) == payload,
                      409);
            return out;
        }
        if (op == "media")
        {
            auto m = dao.item(id);
            auto d = m.kind == "comment" ? parse(m.doc) : post(id);
            if (m.kind == "comment")
            {
                post(m.parent);
                check(m.state == 0 && !blocked(me, m.owner), 404);
            }
            bool found = false;
            for (auto &x : d["media"])
                if (x["key"] == target && num(b, "part") < num(x, "parts"))
                    found = true;
            check(found, 404);
            out["data"] = dao.one("SELECT payload FROM qx_sq_chunk WHERE post=? AND asset=? AND part=?",
                                  {key, target, to_string(num(b, "part"))});
            check(!out["data"].asString().empty(), 404);
            return out;
        }
        if (op == "badge" || op == "init")
        {
            out["unread"] = Json::Int64(
                dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE kind='notice' AND state=0 AND owner=?", {me}));
            if (op == "badge")
                return out;
            out["categories"] = config["categories"];
            out["images"] = config["images"];
            out["prefs"] = prefs;
            out["filters"] = arr();
            dao.read("SELECT kind,target,val FROM qx_sq_edge WHERE owner=? AND kind IN "
                     "('topic','block','mute','push','hideTag','word')",
                     {me}, [&](Row &r) {
                         V x;
                         x["kind"] = col(r, 1);
                         x["target"] = col(r, 2);
                         x["val"] = col(r, 3);
                         out["filters"].append(x);
                     });
            return out;
        }
        if (op == "prefs")
        {
            V p;
            if (prefs.isMember("resetAt"))
                p["resetAt"] = prefs["resetAt"];
            p["chosen"] = strings(b["chosen"], 40, 60);
            p["personal"] = b["personal"] != false;
            p["city"] = text(b, "city", 60);
            p["restricted"] = b["restricted"] == true;
            p["ready"] = true;
            put("prefs", "1", encode(p));
            return out;
        }
        if (op == "reset" || op == "clear")
        {
            dao.exec("DELETE FROM qx_sq_edge WHERE owner=? AND kind IN ('view','hide','skip')", {me});
            if (op == "reset")
            {
                prefs["chosen"] = arr();
                prefs["resetAt"] = Json::Int64(now);
                put("prefs", "1", encode(prefs));
                dao.exec("DELETE FROM qx_sq_edge WHERE owner=? AND kind='topic'", {me});
            }
            return out;
        }
        if (op == "edge")
        {
            check(set<string>{"follow", "block", "topic", "hideTag", "word", "mute", "push"}.count(kind) &&
                  !target.empty());
            auto val = text(b, "val", 40);
            if (kind == "block" || kind == "follow")
            {
                check(target != me &&
                      dao.one("SELECT userName FROM userinfo WHERE userName=?", {target}) == target);
                if (kind == "follow" && !val.empty())
                {
                    allowed();
                    check(!blocked(me, target), 403);
                    check(val == "normal" || val == "special" || val == "silent");
                    auto pp = dao.edge(target, "prefs", "1");
                    if (edge(kind, target).empty())
                    {
                        check(pp.empty() || parse(pp)["restricted"] != true ||
                                  !dao.edge(target, "follow", me).empty(),
                              403);
                        check(dao.count(
                                  "SELECT COUNT(*) FROM qx_sq_edge WHERE owner=? AND kind='follow' AND stamp>?",
                                  {me, to_string(now - 60000)}) < 30,
                              429);
                        notify(target, "粉丝", 0, me);
                    }
                }
                if (kind == "block" && !val.empty())
                {
                    dao.exec("UPDATE qx_sq_item SET state=1 WHERE kind='notice' AND owner=? AND state=0 AND "
                             "INSTR(doc,?)>0",
                             {me, string("\"from\":") + encode(V(target))});
                    dao.exec("DELETE FROM qx_sq_edge WHERE kind='follow' AND ((owner=? AND target=?) OR (owner=? "
                             "AND target=?))",
                             {me, target, target, me});
                }
            }
            put(kind, target, val);
            return out;
        }
        if (op == "read")
        {
            dao.exec("UPDATE qx_sq_item SET state=1 WHERE kind='notice' AND owner=? AND state=0" +
                         string(id ? " AND id=?" : ""),
                     id ? Args{me, key} : Args{me});
            return out;
        }
        if (op == "report")
        {
            rate("report", 60000, 8);
            V r;
            r["reason"] = text(b, "reason", 600);
            check(!r["reason"].asString().empty());
            if (id)
            {
                auto m = dao.item(id);
                if (m.kind == "comment")
                {
                    check(m.state == 0 && !blocked(me, m.owner), 404);
                    post(m.parent);
                }
                else
                    post(id);
                r["target"] = m.owner;
                r["kind"] = m.kind;
            }
            else
            {
                check(!target.empty() && target != me &&
                      dao.one("SELECT userName FROM userinfo WHERE userName=?", {target}) == target);
                r["target"] = target;
                r["kind"] = "user";
            }
            dao.add({0, "report", me, id, now, 0, encode(r)});
            return out;
        }
        if (op == "publish" || op == "comment")
            return publish(b, id, op == "comment", out);
        if (op == "delete" || op == "pin")
        {
            auto m = dao.item(id, true);
            check(m.kind == "post" || m.kind == "comment");
            check(m.owner == me || (m.kind == "comment" && post(m.parent)["author"]["user"] == me), 403);
            if (op == "delete")
            {
                if (m.kind == "post")
                {
                    dao.exec("DELETE FROM qx_sq_chunk WHERE post IN (SELECT id FROM qx_sq_item WHERE "
                             "kind='comment' AND parent=?)",
                             {key});
                    dao.exec("UPDATE qx_sq_item SET state=3,doc='{}' WHERE kind='comment' AND parent=?", {key});
                }
                dao.exec("UPDATE qx_sq_item SET state=3,doc='{}' WHERE id=?", {key});
                dao.exec("DELETE FROM qx_sq_chunk WHERE post=?", {key});
                return out;
            }
            if (m.kind == "comment")
                check(post(m.parent)["author"]["user"] == me, 403);
            auto d = parse(m.doc);
            d["pinned"] = b["on"] == true;
            if (d["pinned"] == true && m.kind == "post")
                check(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE owner=? AND state=0 AND kind='post' AND "
                                "doc LIKE '%\"pinned\":true%'",
                                {me}) < 3,
                      409);
            dao.exec("UPDATE qx_sq_item SET doc=? WHERE id=?", {encode(d), key});
            return out;
        }
        if (op == "act")
        {
            auto m = dao.item(id, true);
            check(m.state == 0, 404);
            const bool comment = m.kind == "comment";
            const auto pid = comment ? m.parent : id;
            auto d = post(pid);
            if (comment)
                check(!blocked(me, m.owner) && kind == "like", 403);
            check(set<string>{"like", "save", "view", "vote", "hide", "skip"}.count(kind));
            string v = text(b, "val", 90);
            if (kind == "like")
                check(
                    set<string>{"", "赞", "❤️ 喜欢", "😂 哈哈", "👍 赞同", "😮 惊讶", "😢 难过", "🔥 太强了"}.count(
                        v));
            if (kind == "like" || kind == "vote")
                allowed();
            if (kind == "vote")
            {
                check(d["options"].isArray() && num(d, "until") > now, 409);
                const auto &choices = b["choices"];
                check(choices.isArray() && choices.size() && (d["multi"] == true || choices.size() == 1));
                set<int> seen;
                for (auto &x : choices)
                    check(x.isUInt() && x.asUInt() < d["options"].size() && seen.insert(x.asInt()).second);
                v = encode(choices);
            }
            if (kind == "like" && !v.empty() && edge(kind, key).empty())
                notify(m.owner, "赞", pid, me);
            put(kind, key, v);
            return out;
        }
        if (op == "detail")
        {
            auto d = post(id);
            stats(d);
            out["item"] = d;
            auto before = num(b, "before", INT64_MAX);
            for (auto &m : dao.items("kind='comment' AND parent=? AND state=0 AND id<? ORDER BY id DESC LIMIT 60",
                                     {key, to_string(before)}))
            {
                out["before"] = Json::Int64(m.id);
                if (blocked(me, m.owner))
                    continue;
                auto c = parse(m.doc);
                c["id"] = Json::Int64(m.id);
                c["author"] = person(m.owner);
                c["stamp"] = Json::Int64(m.stamp);
                c["liked"] = edge("like", to_string(m.id));
                c["likes"] = Json::Int64(dao.count(
                    "SELECT COUNT(*) FROM qx_sq_edge WHERE target=? AND kind='like'", {to_string(m.id)}));
                out["rows"].append(c);
            }
            return out;
        }
        if (op == "people")
        {
            const auto who = target.empty() ? me : target;
            check(!blocked(me, who), 403);
            auto a = person(who);
            a["fans"] =
                Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge WHERE kind='follow' AND target=?", {who}));
            a["following"] =
                Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge WHERE kind='follow' AND owner=?", {who}));
            a["posts"] = Json::Int64(
                dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE owner=? AND kind='post' AND state=0", {who}));
            a["likes"] =
                Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge e JOIN qx_sq_item i ON i.id=e.target WHERE "
                                      "i.kind='post' AND i.state=0 AND i.owner=? AND e.kind='like'",
                                      {who}));
            out["author"] = a;
            Args names;
            const auto after = text(b, "after");
            if (kind == "search")
            {
                auto find = text(b, "q", 90);
                check(!find.empty());
                dao.read("SELECT userName FROM userinfo WHERE userName>? AND (INSTR(nickName,?)>0 OR userName=?) "
                         "ORDER BY userName LIMIT 30",
                         {after, find, find}, [&](Row &r) { names.push_back(col(r, 1)); });
            }
            else if (kind == "fans" || kind == "following")
                dao.read(kind == "fans" ? "SELECT owner FROM qx_sq_edge WHERE target=? AND kind='follow' AND "
                                          "owner>? ORDER BY owner LIMIT 30"
                                        : "SELECT target FROM qx_sq_edge WHERE owner=? AND kind='follow' AND "
                                          "target>? ORDER BY target LIMIT 30",
                         {who, after}, [&](Row &r) { names.push_back(col(r, 1)); });
            for (auto &name : names)
            {
                if (!blocked(me, name))
                    out["rows"].append(person(name));
                out["after"] = name;
            }
            return out;
        }
        if (op == "inbox")
        {
            for (auto &m : dao.items("kind='notice' AND owner=? AND id<? ORDER BY id DESC LIMIT 50",
                                     {me, to_string(num(b, "before", INT64_MAX))}))
            {
                out["before"] = Json::Int64(m.id);
                auto n = parse(m.doc);
                auto from = text(n, "from");
                if (blocked(me, from))
                    continue;
                n["id"] = Json::Int64(m.id);
                n["post"] = Json::Int64(m.parent);
                n["author"] = person(from);
                n["read"] = m.state != 0;
                n["stamp"] = Json::Int64(m.stamp);
                out["rows"].append(n);
            }
            return out;
        }
        check(op == "feed");
        return feed(b, out);
    }
    V publish(const V &b, N id, bool comment, V out)
    {
        allowed();
        auto key = to_string(id);
        auto body = text(b, "body", comment ? 1800 : 12000);
        safe(body);
        V d;
        d["body"] = body;
        d["media"] = arr();
        const auto &files = b["media"];
        check(files.isNull() || files.isArray());
        for (auto &f : files)
        {
            V a;
            a["key"] = text(f, "key", 64);
            a["parts"] = Json::Int64(num(f, "parts"));
            a["type"] = text(f, "type", 10);
            if (comment)
                check(a["type"] == "image");
            d["media"].append(a);
        }
        auto nonce = text(b, "nonce", 64);
        check(!nonce.empty());
        check(!dao.one("SELECT userName FROM userinfo WHERE userName=? FOR UPDATE", {me}).empty());
        auto old = edge("nonce", nonce);
        if (!old.empty())
        {
            out["id"] = Json::Int64(stoll(old));
            return out;
        }
        int state = config["review"] == true ? 1 : 0;
        N ref = 0;
        if (comment)
        {
            rate("comment", 60000, 20);
            auto p = post(id, true);
            check(p["allowComment"] == true, 403);
            auto owner = text(p["author"], "user");
            auto userPrefs = dao.edge(owner, "prefs", "1");
            if (me != owner && !userPrefs.empty() && parse(userPrefs)["restricted"] == true)
                check(!dao.edge(owner, "follow", me).empty(), 403);
            ref = id;
            auto reply = num(b, "reply");
            if (reply)
            {
                auto m = dao.item(reply);
                check(m.parent == id && m.kind == "comment" && m.state == 0 && !blocked(me, m.owner), 404);
                d["reply"] = Json::Int64(reply);
                d["to"] = m.owner;
            }
        }
        else
        {
            d["category"] = text(b, "category", 60);
            check(has(config["categories"], d["category"].asString()));
            d["tags"] = strings(b["tags"], 5, 60);
            d["mentions"] = strings(b["mentions"], 8, 64);
            d["city"] = text(b, "city", 60);
            d["allowShare"] = b["allowShare"] != false;
            d["allowComment"] = b["allowComment"] != false;
            d["private"] = b["private"] == true;
            safe(encode(d["tags"]));
            safe(d["city"].asString());
            ref = num(b, "source");
            if (ref)
            {
                auto p = post(ref, true);
                check(p["allowShare"] == true && num(p, "source") == 0, 403);
                d["source"] = Json::Int64(ref);
            }
            if (!id)
            {
                if (num(b, "runAt"))
                {
                    check(!ref && d["media"].empty());
                    d["run"] = lastRun();
                    check(num(d["run"], "at") == num(b, "runAt"), 409);
                }
                rate("post", 86400000, config["daily"].asInt());
                auto opts = strings(b["options"], 10, 120);
                if (opts.size())
                {
                    check(opts.size() >= 2);
                    safe(encode(opts));
                    d["options"] = opts;
                    d["multi"] = b["multi"] == true;
                    auto h = num(b, "hours", 24);
                    check(h >= 1 && h <= 720);
                    d["until"] = Json::Int64(now + h * 3600000);
                }
            }
            else
            {
                auto m = dao.item(id, true);
                check(m.owner == me && m.kind == "post" && m.state < 2 && m.parent == ref, 403);
                auto prior = parse(m.doc);
                for (auto k : {"options", "multi", "until", "pinned", "featured", "run"})
                    if (prior.isMember(k))
                        d[k] = prior[k];
                d["edited"] = true;
            }
        }
        check(body.find_first_not_of(" \r\n\t") != string::npos || !d["media"].empty() ||
              (!comment && (ref || d.isMember("run"))));
        auto doc = encode(d);
        if (!id || comment)
            check(dao.one("SELECT id FROM qx_sq_item WHERE owner=? AND kind=? AND stamp>? AND doc=? LIMIT 1",
                          {me, comment ? "comment" : "post", to_string(now - 30000), doc})
                      .empty(),
                  409);
        if (!comment && id)
            dao.exec("UPDATE qx_sq_item SET doc=?,state=? WHERE id=?", {doc, to_string(state), key});
        else
            id = dao.add({0, comment ? "comment" : "post", me, ref, now, state, doc});
        attach(d["media"], id, comment ? 1 : config["images"].asInt());
        put("nonce", nonce, to_string(id));
        if (d.isMember("edited"))
        {
            string cond;
            Args keep{to_string(id)};
            for (auto &file : d["media"])
            {
                cond += " AND asset<>?";
                keep.push_back(text(file, "key", 64));
            }
            dao.exec("DELETE FROM qx_sq_chunk WHERE post=?" + cond, keep);
        }
        if (ref && !d.isMember("edited"))
            put(comment ? "reply" : "forward", to_string(ref), "1");
        if (!state)
        {
            if (comment)
            {
                notify(dao.item(ref).owner, "评论", ref, me);
                if (d.isMember("to"))
                    notify(d["to"].asString(), "回复", ref, me);
            }
            else if (!d.isMember("edited"))
                fanout(dao.item(id), d);
        }
        out["id"] = Json::Int64(id);
        out["pending"] = state != 0;
        return out;
    }
    V feed(const V &b, V out)
    {
        const auto channel = text(b, "channel", 24), q = text(b, "q", 100), who = text(b, "user", 64),
                   tag = text(b, "tag", 60);
        N before = num(b, "before", INT64_MAX);
        map<string, set<string>> filters;
        dao.read("SELECT kind,target FROM qx_sq_edge WHERE owner=? AND kind IN "
                 "('hideTag','topic','word','follow','hide','view')",
                 {me}, [&](Row &r) { filters[col(r, 1)].insert(col(r, 2)); });
        map<string, double> interests;
        bool personal = channel == "recommend" && prefs["personal"] != false;
        if (personal)
        {
            for (auto &c : prefs["chosen"])
                interests[c.asString()] += config["interest"].asInt();
            dao.read(
                "SELECT e.kind,p.doc,e.stamp FROM qx_sq_edge e JOIN qx_sq_item p ON p.id=e.target WHERE e.owner=? "
                "AND e.stamp>? AND e.kind IN ('like','save','view','hide','skip','reply','forward') AND "
                "p.kind='post' AND p.state=0 ORDER BY e.stamp DESC LIMIT 200",
                {me, to_string(num(prefs, "resetAt"))}, [&](Row &r) {
                    auto k = col(r, 1);
                    auto d = parse(col(r, 2));
                    auto w = k == "hide" ? -15 : k == "skip" ? -1 : config[k].asInt();
                    interests[text(d, "category")] += w * exp(-double(now - r.getInt64(3)) / 604800000.0);
                });
        }
        string where = "kind='post' AND state=0 AND id<?";
        Args args{to_string(before)};
        if (!tag.empty())
        {
            where += " AND INSTR(doc,?)>0";
            args.push_back(encode(V(tag)));
        }
        if (channel == "city")
        {
            if (text(prefs, "city").empty())
                return out;
            where += " AND INSTR(doc,?)>0";
            args.push_back(encode(prefs["city"]));
        }
        if (b.isMember("ids"))
        {
            check(b["ids"].isArray() && !b["ids"].empty() && b["ids"].size() <= 30);
            string slots;
            for (auto &x : b["ids"])
            {
                check(x.isInt64() && x.asInt64() > 0);
                slots += slots.empty() ? "?" : ",?";
                args.push_back(to_string(x.asInt64()));
            }
            where += " AND id IN (" + slots + ")";
        }
        if (!who.empty())
        {
            where += " AND owner=?";
            args.push_back(who);
        }
        if (channel == "following")
        {
            where += " AND owner IN (SELECT target FROM qx_sq_edge WHERE owner=? AND kind='follow')";
            args.push_back(me);
        }
        // History and bookmarks use the time of the action, not publication time.
        map<string, double> activity;
        if (channel == "history" || channel == "saved")
        {
            const string action = channel == "history" ? "view" : "save";
            const auto anchor =
                before == INT64_MAX
                    ? INT64_MAX
                    : dao.count("SELECT stamp FROM qx_sq_edge WHERE owner=? AND kind=? AND target=?",
                                {me, action, to_string(before)});
            string slots;
            args.front() = to_string(INT64_MAX);
            dao.read("SELECT target FROM qx_sq_edge WHERE owner=? AND kind=? AND "
                     "(stamp<? OR (stamp=? AND target<?)) ORDER BY stamp DESC,target DESC LIMIT 31",
                     {me, action, to_string(anchor), to_string(anchor), to_string(before)}, [&](Row &r) {
                         auto target = col(r, 1);
                         if (activity.size() == 30)
                         {
                             out["before"] = Json::Int64(stoll(args.back()));
                             return;
                         }
                         activity[target] = 31.0 - activity.size();
                         slots += slots.empty() ? "?" : ",?";
                         args.push_back(target);
                     });
            if (activity.empty())
                return out;
            where += " AND id IN (" + slots + ")";
        }
        if (!q.empty())
        {
            where += " AND INSTR(doc,?)>0";
            args.push_back(q);
        }
        struct Hit
        {
            double score;
            V data;
        };
        vector<Hit> hits;
        map<string, int> topics;
        auto rows = dao.items(where + " ORDER BY id DESC LIMIT 30", args);
        Args ids;
        for (auto &m : rows)
            ids.push_back(to_string(m.id));
        preload(ids);
        if (rows.size() == 30 && activity.empty())
            out["before"] = Json::Int64(rows.back().id);
        for (auto &m : rows)
        {
            auto d = parse(m.doc);
            auto id = to_string(m.id);
            if (!visible(m, d) || (!tag.empty() && !has(d["tags"], tag)))
                continue;
            if (channel == "city" && (text(prefs, "city").empty() || prefs["city"] != d["city"]))
                continue;
            if (!q.empty() && text(d, "body", 12000).find(q) == string::npos &&
                encode(d["tags"]).find(q) == string::npos && text(d, "category").find(q) == string::npos)
                continue;
            bool hide = filters["hide"].count(id) > 0;
            for (auto &w : filters["word"])
                if (d["body"].asString().find(w) != string::npos)
                    hide = true;
            for (auto &t : d["tags"])
                if (filters["hideTag"].count(t.asString()))
                    hide = true;
            if (hide && who.empty() && channel != "saved" && channel != "history")
                continue;
            d["id"] = Json::Int64(m.id);
            d["stamp"] = Json::Int64(m.stamp);
            d["author"] = person(m.owner);
            stats(d);
            auto author = m.owner;
            double hours = double(now - m.stamp) / 3600000;
            double heat = (d["likes"].asDouble() * config["like"].asInt() +
                           d["comments"].asDouble() * config["reply"].asInt() +
                           d["shares"].asDouble() * config["forward"].asInt() + 1) /
                          pow(1 + hours / 12, 1.2);
            double score = channel == "hot" ? heat : 0;
            if (personal)
            {
                score = heat + interests[text(d, "category")] + config["fresh"].asInt() / (1 + hours);
                if (filters["follow"].count(author))
                    score += config["follow"].asInt();
                if (filters["view"].count(id))
                    score -= 25;
            }
            for (auto &t : d["tags"])
            {
                topics[t.asString()] += 1 + int(heat);
                if (personal && filters["topic"].count(t.asString()))
                    score += config["interest"].asInt();
            }
            if (!who.empty() && d["pinned"] == true)
                score += 1000000;
            if ((personal || channel == "hot") && d["featured"] == true)
                score += 10000;
            if (!activity.empty())
                score = activity[id];
            hits.push_back({score, d});
        }
        stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.score > b.score; });
        string prev;
        while (!hits.empty())
        {
            auto it = hits.begin();
            if (personal && it->data["author"]["user"] == prev)
            {
                auto other = find_if(it, hits.end(), [&](auto &h) { return h.data["author"]["user"] != prev; });
                if (other != hits.end())
                    it = other;
            }
            prev = it->data["author"]["user"].asString();
            out["rows"].append(it->data);
            hits.erase(it);
        }
        for (auto &t : config["featured"])
            topics[t.asString()] += 100000;
        vector<pair<int, string>> rank;
        for (auto &t : topics)
            if (!has(config["hidden"], t.first) && !filters["hideTag"].count(t.first))
                rank.emplace_back(t.second, t.first);
        sort(rank.rbegin(), rank.rend());
        out["topics"] = arr();
        for (auto &t : rank)
        {
            out["topics"].append(t.second);
            if (out["topics"].size() >= 15)
                break;
        }
        if (!tag.empty())
            out["followers"] =
                Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge WHERE kind='topic' AND target=?", {tag}));
        return out;
    }
    V manage(const V &b, string op, N id, string kind, string target, V out)
    {
        auto key = to_string(id);
        if (op == "media")
        {
            out["data"] = dao.one("SELECT payload FROM qx_sq_chunk WHERE post=? AND asset=? AND part=?",
                                  {key, target, to_string(num(b, "part"))});
            check(id && out["data"] != "", 404);
            return out;
        }
        if (op != "list")
            check(!text(b, "reason", 300).empty());
        if (op == "config")
        {
            auto c = b["config"];
            check(c.isObject());
            V next;
            for (auto k : {"words", "categories", "featured", "hidden"})
                next[k] = strings(c[k], k == string("words") ? 100 : 40, 60);
            check(!next["categories"].empty());
            next["review"] = c["review"] == true;
            for (auto field : {"tipPrices", "tipCap", "tips"})
                next[field] = c.isMember(field) ? c[field] : config[field];
            check(next["tips"].isBool() && next["tipPrices"].isArray() && next["tipPrices"].size() == 6);
            for (auto &v : next["tipPrices"])
                check(v.isInt() && v.asInt() > 0 && v.asInt() <= 9999);
            check(num(next, "tipCap") > 0 && num(next, "tipCap") <= 100000);
            for (auto k :
                 {"daily", "images", "interest", "like", "save", "view", "reply", "forward", "fresh", "follow"})
            {
                auto v = num(c, k);
                check(v <= 500 && (string(k) != "images" || (v > 0 && v <= 9)));
                next[k] = Json::Int64(v);
            }
            dao.put({"", "config", "1", encode(next), now});
            config = next;
        }
        else if (op == "author")
        {
            check(!target.empty() &&
                  dao.one("SELECT userName FROM userinfo WHERE userName=?", {target}) == target);
            check(kind == "verified" || kind == "official" || kind == "ban" || kind == "profile");
            if (kind == "profile")
                check(text(b, "val").empty());
            dao.put({target, kind, "1", text(b, "val", 80), now});
        }
        else if (op == "moderate")
        {
            auto m = dao.item(id, true);
            check(m.state != 3 && (m.kind == "post" || m.kind == "comment" || m.kind == "report"));
            auto d = parse(m.doc);
            if (kind == "recommend")
            {
                check(m.kind == "post" && m.state == 0);
                d["featured"] = b["on"] == true;
            }
            else
            {
                check(kind == "approve" || kind == "remove" || kind == "resolve");
                check((m.kind == "report") == (kind == "resolve"));
                int state = kind == "approve" ? 0 : 2;
                dao.exec("UPDATE qx_sq_item SET state=? WHERE id=?", {to_string(state), key});
                if (!state && m.state == 1)
                {
                    if (m.kind == "post" && !d.isMember("edited"))
                        fanout(m, d);
                    if (m.kind == "comment")
                    {
                        notify(dao.item(m.parent).owner, "评论", m.parent, m.owner);
                        if (d.isMember("to"))
                            notify(d["to"].asString(), "回复", m.parent, m.owner);
                    }
                }
                V n;
                n["type"] = "系统";
                n["from"] = m.owner;
                n["message"] = kind == "resolve" ? "举报已处理" : state ? "内容已下架" : "内容已通过审核";
                if (dao.edge(m.owner, "mute", "系统").empty())
                {
                    dao.add(
                        {0, "notice", m.owner, state ? 0 : (m.kind == "post" ? id : m.parent), now, 0, encode(n)});
                    if (!dao.edge(m.owner, "push", "系统").empty())
                        deliveries["系统"].push_back(m.owner);
                }
            }
            dao.exec("UPDATE qx_sq_item SET doc=? WHERE id=?", {encode(d), key});
        }
        else
            check(op == "list");
        if (op != "list")
        {
            V log;
            log["op"] = op;
            log["kind"] = kind;
            log["target"] = target;
            log["reason"] = text(b, "reason", 300);
            if (op == "config")
            {
                log["tips"] = config["tips"];
                log["tipCap"] = config["tipCap"];
                log["tipPrices"] = config["tipPrices"];
            }
            if (op == "author")
                log["val"] = text(b, "val", 80);
            dao.add({0, "audit", me, id, now, 0, encode(log)});
            return out;
        }
        out["config"] = config;
        for (auto k : {"post", "comment", "report"})
            out["counts"][k] =
                Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE kind=? AND state=0", {k}));
        out["counts"]["pending"] =
            Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE state=1 AND kind IN ('post','comment')"));
        auto q = text(b, "q", 90);
        if (kind == "author")
        {
            dao.read("SELECT owner,kind,val FROM qx_sq_edge WHERE kind IN ('ban','verified','official','profile') "
                     "AND INSTR(owner,?)>0 "
                     "ORDER BY stamp DESC LIMIT 100",
                     {q}, [&](Row &r) {
                         V a;
                         a["owner"] = col(r, 1);
                         a["kind"] = col(r, 2);
                         a["val"] = col(r, 2) == "profile" ? text(parse(col(r, 3)), "bio", 360) : col(r, 3);
                         out["rows"].append(a);
                     });
            return out;
        }
        check(set<string>{"post", "comment", "report", "audit", "pending", "tip"}.count(kind));
        auto clause = kind == "pending" ? "state=1 AND kind IN ('post','comment')" : string("kind='") + kind + "'";
        for (auto &m : dao.items(
                 clause + " AND id<? AND (INSTR(doc,?)>0 OR INSTR(owner,?)>0 OR id=?) ORDER BY id DESC LIMIT 30",
                 {to_string(num(b, "before", INT64_MAX)), q, q,
                  q.find_first_not_of("0123456789") == string::npos && !q.empty() ? q : "0"}))
        {
            V x = parse(m.doc);
            x["id"] = Json::Int64(m.id);
            x["kindName"] = m.kind;
            x["owner"] = m.owner;
            x["parent"] = Json::Int64(m.parent);
            x["stamp"] = Json::Int64(m.stamp);
            x["state"] = m.state;
            out["rows"].append(x);
        }
        return out;
    }
};
} // namespace
Json::Value Service::handle(const Json::Value &body, const std::string &actor, bool admin)
{
    auto db = DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Session s{{*db}, actor, admin, 0};
    s.now = s.dao.count("SELECT CAST(UNIX_TIMESTAMP(NOW(3))*1000 AS SIGNED)");
    V out = s.run(body);
    db->commit();
    for (auto &batch : s.deliveries)
    {
        V extras;
        extras["eventType"] = "square";
        try
        {
            JPushService::pushToUsers(batch.second, "星广场", "你有新的" + batch.first + "提醒", extras);
        }
        catch (...)
        {
        }
    }
    return out;
}
} // namespace square
