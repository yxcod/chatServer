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
        if (post)
        {
            auto m = dao.item(post);
            auto d = parse(m.doc);
            auto hid = num(d, "hub");
            if (hid)
            {
                auto h = room(hid);
                auto role = dao.edge(who, "hubRole", to_string(hid));
                if (h["state"] != 0 || role == "blocked" || (h["closed"] == true && !member(role)))
                    return;
            }
        }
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
    map<pair<string, string>, bool> pairBlocks;
    bool blocked(string a, string b)
    {
        const auto pair = make_pair(a, b);
        if (!pairBlocks.count(pair))
            pairBlocks[pair] = checkBlock(a, b);
        return pairBlocks[pair];
    }
    bool checkBlock(string a, string b)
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
                 "WHERE p.kind='post' AND p.owner=? AND p.state=0 AND p.parent=0 AND INSTR(p.doc,?)=0 AND "
                 "INSTR(p.doc,?)=0",
                 {who, "\"private\":true", "\"sealed\":true"}, [&](Row &r) {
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
    // Membership and moderation live alongside existing square edges. A post's circle is immutable.
    map<N, V> rooms;
    bool member(const string &role)
    {
        return role == "owner" || role == "mod" || role == "member";
    }
    bool staff(const string &role)
    {
        return role == "owner" || role == "mod";
    }
    N day(N at)
    {
        return (at + 28800000) / 86400000;
    }
    V room(N id)
    {
        if (rooms.count(id))
            return rooms[id];
        auto m = dao.item(id);
        check(m.kind == "hub", 404);
        V h = parse(m.doc);
        h["id"] = Json::Int64(id);
        h["owner"] = m.owner;
        h["state"] = m.state;
        h["role"] = edge("hubRole", to_string(id));
        return rooms[id] = h;
    }
    bool accessible(const V &h)
    {
        auto role = text(h, "role");
        return admin || (h["state"] == 0 && role != "blocked" && (h["closed"] != true || member(role)));
    }
    void enrich(V &d)
    {
        auto hid = num(d, "hub");
        if (hid)
        {
            auto h = room(hid);
            d["hubName"] = h["name"];
            d["manager"] = staff(text(h, "role"));
            d["title"] = dao.edge(text(d["author"], "user"), "hubTitle", to_string(hid));
        }
        if (num(d, "best") &&
            dao.one("SELECT id FROM qx_sq_item WHERE kind='comment' AND state=0 AND id=? AND parent=?",
                    {to_string(num(d, "best")), to_string(num(d, "id"))})
                .empty())
            d.removeMember("best");
        if (d["format"] == "连载")
            d["subscribed"] = !edge("serial", to_string(num(d, "id"))).empty();
    }
    void writable(N id, bool publishing)
    {
        auto h = room(id);
        auto r = text(h, "role");
        check(accessible(h) && member(r), 403);
        auto mute = edge("hubMute", to_string(id));
        check(mute.empty() || stoll(mute) <= now, 403);
        if (publishing)
            check(h["staffOnly"] != true || staff(r), 403);
    }
    void message(const string &who, const string &msg, N hid, N pid = 0)
    {
        if (who == me || blocked(me, who) || !dao.edge(who, "mute", "星圈").empty())
            return;
        V n;
        n["type"] = "星圈";
        n["message"] = msg;
        n["from"] = me;
        n["hub"] = Json::Int64(hid);
        if (!dao.edge(who, "push", "星圈").empty())
            deliveries["星圈"].push_back(who);
        dao.add({0, "notice", who, pid, now, 0, encode(n)});
    }
    V directory(const V &b, V out)
    {
        string q = text(b, "q", 90);
        out["categories"] = config["categories"];
        out["topics"] = arr();
        map<string, set<string>> authors;
        map<string, int> heat;
        map<string, int> recent, counts, posts;
        map<string, string> roles;
        set<string> ignored;
        dao.read("SELECT target,COUNT(*) FROM qx_sq_edge WHERE kind='hubRole' AND val IN ('owner','member','mod') "
                 "GROUP BY target",
                 {}, [&](Row &r) { counts[col(r, 1)] = int(r.getInt64(2)); });
        dao.read("SELECT e.val,COUNT(*) FROM qx_sq_edge e JOIN qx_sq_item p ON e.target=CAST(p.id AS CHAR) WHERE "
                 "e.kind='hubPost' AND p.state=0 AND p.stamp>? GROUP BY e.val",
                 {to_string(now - 604800000)}, [&](Row &r) { posts[col(r, 1)] = int(r.getInt64(2)); });
        dao.read("SELECT target,kind,val FROM qx_sq_edge WHERE owner=? AND kind IN ('hubRole','hubHide')", {me},
                 [&](Row &r) {
                     if (col(r, 2) == "hubRole")
                         roles[col(r, 1)] = col(r, 3);
                     else
                         ignored.insert(col(r, 1));
                 });
        dao.read("SELECT target FROM qx_sq_edge WHERE owner=? AND kind='hubVisit' ORDER BY stamp DESC LIMIT 20",
                 {me}, [&](Row &r) { recent[col(r, 1)] = 20 - int(recent.size()); });
        for (auto &m : dao.items("kind='hub' AND state<3 ORDER BY id DESC", {}))
        {
            auto h = parse(m.doc);
            auto k = to_string(m.id);
            auto role = roles[k];
            if (m.state && m.owner != me)
                continue;
            if (role == "blocked")
                h["blocked"] = true;
            if (!q.empty() && text(h, "name").find(q) == string::npos &&
                encode(h["tags"]).find(q) == string::npos && k != q)
                continue;
            h["id"] = Json::Int64(m.id);
            h["state"] = m.state;
            h["role"] = role;
            h["recent"] = recent[k];
            h["members"] = counts[k];
            h["activity"] = counts[k] + (h["closed"] == true && !member(role) ? 0 : posts[k] * 5);
            rooms[m.id] = h;
            if (!member(role))
                h.removeMember("groups");
            if (h["closed"] == true && !member(role))
                for (auto f : {"groups", "notice", "rules"})
                    h.removeMember(f);
            h["suggest"] = prefs["personal"] != false && has(prefs["chosen"], text(h, "category"));
            h["muted"] = ignored.count(k) > 0 || role == "blocked";
            out["rows"].append(h);
        }
        set<string> hidden;
        dao.read("SELECT target FROM qx_sq_edge WHERE owner=? AND kind='hideTag'", {me},
                 [&](Row &r) { hidden.insert(col(r, 1)); });
        if (b["onlyHubs"] == true)
            return out;
        for (auto &m : dao.items("kind='post' AND state=0 AND stamp>? ORDER BY id DESC LIMIT 1500",
                                 {to_string(now - 604800000)}))
        {
            auto d = parse(m.doc);
            if (d["private"] == true || d["sealed"] == true || ignored.count(to_string(num(d, "hub"))) ||
                !visible(m, d))
                continue;
            for (auto &t : d["tags"])
            {
                auto s = t.asString();
                if (hidden.count(s))
                    continue;
                if (authors[s].insert(m.owner).second)
                    heat[s] += 1 + (now - m.stamp < 86400000 ? 4 : 0);
            }
        }
        for (auto &t : config["featured"])
            if (!has(config["hidden"], t.asString()) && !hidden.count(t.asString()))
                heat[t.asString()] += 10000;
        vector<pair<int, string>> list;
        for (auto &e : heat)
            list.emplace_back(e.second, e.first);
        sort(list.rbegin(), list.rend());
        for (auto &e : list)
        {
            V x;
            x["tag"] = e.second;
            x["authors"] = int(authors[e.second].size());
            x["score"] = e.first;
            out["topics"].append(x);
            if (out["topics"].size() == 40)
                break;
        }
        return out;
    }
    V roster(N id, V out)
    {
        auto key = to_string(id);
        auto h = room(id);
        auto role = text(h, "role");
        check(admin || (accessible(h) && member(role)), 403);
        map<string, V> people;
        dao.read("SELECT e.owner,e.val,COALESCE(u.nickName,''),COALESCE(u.avatar,'') FROM qx_sq_edge e LEFT JOIN "
                 "userinfo u ON u.userName=e.owner WHERE e.kind='hubRole' AND e.target=?",
                 {key}, [&](Row &r) {
                     auto u = col(r, 1), v = col(r, 2);
                     if (!admin && !member(v) && !staff(role))
                         return;
                     auto &a = people[u];
                     a["user"] = u;
                     a["name"] = col(r, 3).empty() ? u : col(r, 3);
                     a["avatar"] = col(r, 4);
                     a["role"] = v;
                 });
        dao.read(
            "SELECT owner,kind,val FROM qx_sq_edge WHERE target=? AND kind IN ('hubTitle','hubSign','hubMute')",
            {key}, [&](Row &r) {
                auto u = col(r, 1);
                if (!people.count(u))
                    return;
                auto &a = people[u];
                auto k = col(r, 2);
                if (k == "hubSign")
                    a["sign"] = parse(col(r, 3));
                else
                    a[k] = col(r, 3);
            });
        // Score only still-visible contributions. Enforce daily caps by contributor.
        map<pair<string, N>, int> posts, replies, likes;
        map<string, int> points;
        dao.read("SELECT p.owner,p.stamp,p.doc FROM qx_sq_item p JOIN qx_sq_edge e ON e.target=CAST(p.id AS CHAR) "
                 "AND e.kind='hubPost' WHERE e.val=? AND p.state=0 AND p.kind='post'",
                 {key}, [&](Row &r) {
                     auto u = col(r, 1);
                     if (++posts[{u, day(r.getInt64(2))}] <= 3)
                         points[u] += 10;
                     if (parse(col(r, 3))["fine"] == true)
                         points[u] += 50;
                 });
        dao.read("SELECT c.owner,c.stamp FROM qx_sq_item c JOIN qx_sq_item p ON c.parent=p.id JOIN qx_sq_edge e "
                 "ON e.target=CAST(p.id AS CHAR) AND e.kind='hubPost' WHERE e.val=? AND p.state=0 AND c.state=0 "
                 "AND c.kind='comment'",
                 {key}, [&](Row &r) {
                     auto u = col(r, 1);
                     if (++replies[{u, day(r.getInt64(2))}] <= 10)
                         points[u] += 2;
                 });
        dao.read("SELECT p.owner,l.stamp FROM qx_sq_item p JOIN qx_sq_edge e ON e.target=CAST(p.id AS CHAR) AND "
                 "e.kind='hubPost' JOIN qx_sq_edge l ON l.target=e.target AND l.kind='like' WHERE e.val=? AND "
                 "p.state=0 AND l.owner<>p.owner",
                 {key}, [&](Row &r) {
                     auto u = col(r, 1);
                     if (++likes[{u, day(r.getInt64(2))}] <= 20)
                         points[u]++;
                 });
        for (auto &pair : people)
        {
            auto &a = pair.second;
            auto xp = points[pair.first] + a["sign"]["points"].asInt();
            int level = 1;
            for (int n : {20, 60, 150, 300, 600, 1200, 2500, 5000, 10000})
                if (xp >= n)
                    ++level;
            a["xp"] = xp;
            a["level"] = level;
            a["checked"] = a["sign"]["day"].asInt64() == day(now);
            a["medal"] = a["sign"]["streak"].asInt() >= 7 ? "七日之约"
                         : level >= 5                     ? "活跃之星"
                         : level >= 2                     ? "初露锋芒"
                                                          : "";
            out["rows"].append(a);
        }
        out["hub"] = h;
        out["today"] = Json::Int64(day(now));
        return out;
    }
    V hubAction(const V &b, N id, string k, string u, V out)
    {
        auto key = to_string(id);
        if (k == "members")
            return roster(id, out);
        if (k == "visit")
        {
            check(accessible(room(id)), 403);
            put("hubVisit", key, "1");
            return out;
        }
        allowed();
        if (k == "create")
        {
            auto name = text(b, "name", 64);
            const auto letters =
                count_if(name.begin(), name.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; });
            check(letters >= 2 && letters <= 16 && name.front() != ' ' && name.back() != ' ' &&
                  name.find_first_of("\r\n\t") == string::npos);
            rate("hub", 86400000, 1);
            check(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE owner=? AND kind='hub' AND state<3", {me}) <
                      num(config, "hubLimit", 3),
                  429);
            check(dao.one("SELECT val FROM qx_sq_edge WHERE owner='' AND kind='hubName' AND target=? FOR UPDATE",
                          {name})
                      .empty(),
                  409);
            V h;
            h["name"] = name;
            h["bio"] = text(b, "bio", 600);
            h["category"] = text(b, "category", 60);
            check(has(config["categories"], text(h, "category")));
            h["tags"] = strings(b["tags"], 5, 60);
            h["rules"] = text(b, "rules", 900);
            h["closed"] = b["closed"] == true;
            h["approval"] = h["closed"] == true || b["approval"] == true;
            h["cover"] = int(num(b, "cover") % 4);
            safe(encode(h));
            int state = config["hubReview"] == true || name.find("官方") != string::npos ? 1 : 0;
            auto created = dao.add({0, "hub", me, 0, now, state, encode(h)});
            put("hubRole", to_string(created), "owner");
            dao.put({"", "hubName", name, to_string(created), now});
            out["id"] = Json::Int64(created);
            out["pending"] = state == 1;
            return out;
        }
        auto h = room(id);
        auto r = text(h, "role");
        auto owner = text(h, "owner");
        auto v = text(b, "val", 1000);
        if (k == "appeal")
        {
            check(!v.empty());
            rate("appeal", 86400000, 3);
            V x;
            x["body"] = v;
            x["name"] = h["name"];
            dao.add({0, "appeal", me, id, now, 0, encode(x)});
            return out;
        }
        check(h["state"] == 0, 403);
        if (k == "join")
        {
            check(r.empty() || r == "invite", 403);
            check(!blocked(me, owner), 403);
            bool wait = h["approval"] == true && r != "invite";
            put("hubRole", key, wait ? "request" : "member");
            if (wait)
                message(owner, me + " 申请加入 " + text(h, "name"), id);
            return out;
        }
        if (k == "leave")
        {
            check(r != "owner" && r != "blocked", 403);
            put("hubRole", key, "");
            put("hubTitle", key, "");
            return out;
        }
        if (k == "hide")
        {
            put("hubHide", key, v.empty() ? "" : "1");
            return out;
        }

        writable(id, false);
        if (k == "sign")
        {
            auto raw = edge("hubSign", key);
            auto a = raw.empty() ? V() : parse(raw);
            auto today = day(now);
            if (a["day"].asInt64() == today)
                return out;
            int n = a["day"].asInt64() == today - 1 ? a["streak"].asInt() + 1 : 1;
            a["day"] = Json::Int64(today);
            a["total"] = a["total"].asInt() + 1;
            a["streak"] = n;
            a["points"] = a["points"].asInt() + int(num(config, "signXp", 5)) + (n % 7 == 0 ? 20 : 0);
            put("hubSign", key, encode(a));
            return out;
        }
        if (k == "groupApply")
        {
            check(!v.empty() && has(h["groups"], v));
            check(dao.count(
                      "SELECT COUNT(*) FROM qx_sq_edge WHERE owner=? AND kind='groupAsk' AND target=? AND stamp>?",
                      {me, v, to_string(now - 86400000)}) == 0,
                  429);
            auto host = dao.one("SELECT creatorId FROM groupChat WHERE groupId=? AND isActive=1", {v});
            check(!host.empty() && host != me && !blocked(me, host), 403);
            message(host, me + " 申请加入关联群 " + v + "，请在群管理中邀请该账号", id);
            put("groupAsk", v, "1");
            return out;
        }
        check(staff(r), 403);
        if (k == "settings")
        {
            auto m = dao.item(id, true);
            auto x = parse(m.doc);
            x["notice"] = text(b, "notice", 900);
            x["rules"] = text(b, "rules", 900);
            x["bio"] = text(b, "bio", 600);
            x["staffOnly"] = b["staffOnly"] == true;
            x["approval"] = x["closed"] == true || b["approval"] == true;
            x["cover"] = int(num(b, "cover") % 4);
            if (r == "owner")
            {
                auto groups = strings(b["groups"], 6, 32);
                for (auto &g : groups)
                    check(g.asString().find_first_not_of("0123456789") == string::npos &&
                              dao.one("SELECT creatorId FROM groupChat WHERE groupId=? AND isActive=1",
                                      {g.asString()}) == me,
                          403);
                x["groups"] = groups;
            }
            safe(encode(x));
            dao.exec("UPDATE qx_sq_item SET doc=? WHERE id=?", {encode(x), key});
        }
        else
        {
            check(!u.empty() && u != me && u != owner &&
                      dao.one("SELECT userName FROM userinfo WHERE userName=?", {u}) == u,
                  403);
            auto old = dao.edge(u, "hubRole", key);
            if (k == "invite")
                check(dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE kind='hubLog' AND owner=? AND stamp>?",
                                {me, to_string(now - 60000)}) < 20,
                      429);
            check(old != "mod" || r == "owner", 403);
            string next = old;
            if (k == "approve" || k == "reject")
            {
                check(old == "request");
                next = k == "approve" ? "member" : "";
            }
            else if (k == "invite")
            {
                check(old.empty() && !blocked(u, me));
                next = "invite";
            }
            else if (k == "unblock")
            {
                check(old == "blocked");
                next = "";
            }
            else
            {
                check(member(old));
                if (k == "title")
                {
                    check(v.size() <= 60);
                    safe(v);
                    dao.put({u, "hubTitle", key, v, now});
                }
                else if (k == "mute")
                {
                    auto hours = num(b, "hours");
                    check(hours <= 720);
                    dao.put({u, "hubMute", key, hours ? to_string(now + hours * 3600000) : "", now});
                }
                else if (k == "kick" || k == "block")
                {
                    next = k == "kick" ? "" : "blocked";
                    dao.put({u, "hubTitle", key, "", now});
                }
                else
                {
                    check(r == "owner", 403);
                    if (k == "transfer")
                    {
                        dao.exec("UPDATE qx_sq_item SET owner=? WHERE id=?", {u, key});
                        put("hubRole", key, "member");
                        next = "owner";
                    }
                    else
                    {
                        check(k == "mod");
                        next = old == "mod" ? "member" : "mod";
                    }
                }
            }
            dao.put({u, "hubRole", key, next, now});
            message(u, k == "invite" ? "邀请你加入星圈" : "你的圈内权限已更新", id);
        }
        V log;
        log["kind"] = k;
        log["target"] = u;
        dao.add({0, "hubLog", me, id, now, 0, encode(log)});
        return out;
    }

    bool visible(const ItemModel &m, const V &d)
    {
        if (m.kind != "post" || m.state != 0)
            return false;
        if (num(d, "hub") && !accessible(room(num(d, "hub"))))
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
        enrich(d);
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
    void serialNotice(const ItemModel &parent, const string &from)
    {
        if (parent.owner != from || parent.state != 0)
            return;
        auto d = parse(parent.doc);
        if (d["format"] != "连载")
            return;
        Args subs;
        dao.read("SELECT owner FROM qx_sq_edge WHERE kind='serial' AND target=?", {to_string(parent.id)},
                 [&](Row &r) { subs.push_back(col(r, 1)); });
        for (auto &u : subs)
            if (d["private"] != true || !dao.edge(u, "follow", from).empty())
                notify(u, "连载更新", parent.id, from);
    }
    void fanout(const ItemModel &m, const V &d)
    {
        if (d["sealed"] == true)
            return;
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
        if (admin && op == "hubOps")
            dao.item(id, true);
        if (!admin && (op == "hub" || op == "publish" || op == "comment" || op == "thread"))
        {
            if (op == "hub" && id && kind != "members")
                check(dao.item(id, true).kind == "hub", 404);
            check(!dao.one("SELECT userName FROM userinfo WHERE userName=? FOR UPDATE", {me}).empty(), 403);
        }
        auto conf = dao.edge("", "config", "1");
        config = conf.empty() ? defaults() : parse(conf);
        if (!config.isMember("tipPrices"))
        {
            config["tips"] = true;
            config["tipCap"] = 2000;
            config["tipPrices"] = parse("[1,6,18,66,188,520]");
        }
        if (!config.isMember("hubLimit"))
        {
            config["hubLimit"] = 3;
            config["signXp"] = 5;
            config["hubReview"] = false;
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
        if (op == "directory")
            return directory(b, out);
        if (op == "hub")
            return hubAction(b, id, kind, target, out);
        if (op == "thread")
        {
            allowed();
            auto d = post(id, true);
            auto h = num(d, "hub");
            bool mine = d["author"]["user"] == me;
            if (kind == "subscribe")
            {
                check(d["format"] == "连载");
                put("serial", key, b["on"] == true ? "1" : "");
                return out;
            }
            if (kind == "read")
            {
                auto m = dao.item(num(b, "comment"));
                check(m.parent == id && m.kind == "comment" && m.state == 0);
                put("bookmarkFloor", key,
                    to_string(
                        dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE parent=? AND kind='comment' AND id<=?",
                                  {key, to_string(m.id)})));
                return out;
            }
            if (h)
                writable(h, false);
            auto raw = parse(dao.item(id).doc);
            if (kind == "best")
            {
                check(mine && d["format"] == "提问", 403);
                auto m = dao.item(num(b, "comment"));
                check(m.kind == "comment" && m.parent == id && m.state == 0 && m.owner != me &&
                      !blocked(me, m.owner));
                raw["best"] = Json::Int64(m.id);
                notify(m.owner, "采纳", id, me);
            }
            else if (kind == "flash")
            {
                check(mine, 403);
                auto fid = num(b, "room");
                check(dao.one("SELECT creator FROM qx_flash_room WHERE id=? AND state='live' AND expires>?",
                              {to_string(fid), to_string(now)}) == me,
                      403);
                auto meta = parse(dao.one("SELECT meta FROM qx_flash_room WHERE id=? AND state='live' FOR UPDATE",
                                          {to_string(fid)}));
                check(meta["owner"] == me && meta["valid"].asInt64() > now, 409);
                raw["flashUntil"] = meta["valid"];
                raw["flash"] = Json::Int64(fid);
            }
            else
            {
                check(h && staff(text(room(h), "role")), 403);
                check(kind == "fine" || kind == "top" || kind == "remove");
                if (kind == "remove")
                    dao.exec("UPDATE qx_sq_item SET state=2 WHERE id=?", {key});
                else
                    raw[kind] = b["on"] == true;
                V log;
                log["kind"] = kind;
                log["post"] = Json::Int64(id);
                dao.add({0, "hubLog", me, h, now, 0, encode(log)});
            }
            dao.exec("UPDATE qx_sq_item SET doc=? WHERE id=?", {encode(raw), key});
            return out;
        }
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
            if (num(d, "flash"))
            {
                auto meta = dao.one("SELECT meta FROM qx_flash_room WHERE id=? AND state='live' AND expires>?",
                                    {to_string(num(d, "flash")), to_string(now)});
                if (!meta.empty())
                {
                    auto x = parse(meta);
                    if (x["valid"] == d["flashUntil"] && x["valid"].asInt64() > now &&
                        x["owner"] == d["author"]["user"])
                        d["ticket"] = x["invite"];
                }
            }
            out["item"] = d;
            out["marker"] = edge("bookmarkFloor", key);
            auto before = num(b, "before", INT64_MAX);
            bool asc = b["asc"] == true;
            Args bind{key};
            string cond = "kind='comment' AND parent=? AND state=0";
            if (b["only"] == true)
            {
                cond += " AND owner=?";
                bind.push_back(text(d["author"], "user"));
            }
            if (num(b, "floor"))
            {
                auto pos = dao.items("kind='comment' AND parent=? ORDER BY id LIMIT 1 OFFSET " +
                                         to_string(num(b, "floor") - 1),
                                     {key});
                check(!pos.empty(), 400);
                before = pos.front().id - 1;
                asc = true;
            }
            if (asc && !b.isMember("before") && !num(b, "floor"))
                before = 0;
            bind.push_back(to_string(before));
            auto page = dao.items(
                cond + (asc ? " AND id>? ORDER BY id LIMIT 60" : " AND id<? ORDER BY id DESC LIMIT 60"), bind);
            map<N, N> floors;
            if (!page.empty())
            {
                auto limits = minmax(page.front().id, page.back().id);
                N index = dao.count("SELECT COUNT(*) FROM qx_sq_item WHERE kind='comment' AND parent=? AND id<?",
                                    {key, to_string(limits.first)});
                dao.read("SELECT id FROM qx_sq_item WHERE kind='comment' AND parent=? AND id BETWEEN ? AND ? "
                         "ORDER BY id",
                         {key, to_string(limits.first), to_string(limits.second)},
                         [&](Row &r) { floors[r.getInt64(1)] = ++index; });
            }
            for (auto &m : page)
            {
                if (page.size() == 60)
                    out["before"] = Json::Int64(m.id);
                if (blocked(me, m.owner))
                    continue;
                auto c = parse(m.doc);
                c["id"] = Json::Int64(m.id);
                c["author"] = person(m.owner);
                c["floor"] = Json::Int64(floors[m.id]);
                if (num(d, "hub"))
                    c["title"] = dao.edge(m.owner, "hubTitle", to_string(num(d, "hub")));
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
                if (m.parent)
                {
                    try
                    {
                        post(m.parent);
                    }
                    catch (int e)
                    {
                        if (e == 404)
                            continue;
                        throw;
                    }
                }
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
            if (num(p, "hub"))
                writable(num(p, "hub"), false);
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
            N hid = num(b, "hub");
            if (id)
            {
                auto m = dao.item(id, true);
                check(m.kind == "post" && m.owner == me, 403);
                hid = num(parse(m.doc), "hub");
            }
            if (hid)
            {
                writable(hid, true);
                d["hub"] = Json::Int64(hid);
                if (room(hid)["closed"] == true)
                {
                    d["sealed"] = true;
                    d["allowShare"] = false;
                }
            }
            if (!id)
            {
                auto f = text(b, "format");
                check(f.empty() || f == "普通" || f == "连载" || f == "提问");
                if (!f.empty())
                    d["format"] = f;
            }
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
                for (auto k : {"options", "multi", "until", "pinned", "featured", "run", "format", "top", "fine",
                               "best", "flash", "flashUntil"})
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
        if (num(d, "hub"))
            put("hubPost", to_string(id), to_string(num(d, "hub")));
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
                auto parent = dao.item(ref);
                serialNotice(parent, me);
                notify(parent.owner, "评论", ref, me);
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
                 "('hideTag','topic','word','follow','hide','view','hubHide')",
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
        auto hid = num(b, "hub");
        if (hid)
        {
            auto h = room(hid);
            check(accessible(h), 403);
            if (!member(text(h, "role")))
                h.removeMember("groups");
            h["members"] = Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge WHERE kind='hubRole' AND val IN "
                                                 "('member','mod','owner') AND target=?",
                                                 {to_string(hid)}));
            out["hub"] = h;
            where += " AND id IN (SELECT target FROM qx_sq_edge WHERE kind='hubPost' AND val=?)";
            args.push_back(to_string(hid));
        }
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
        if (channel == "fine")
        {
            where += " AND INSTR(doc,?)>0";
            args.push_back("\"fine\":true");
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
        if (hid && !b.isMember("before") && channel != "fine" && q.empty() && !b.isMember("ids"))
        {
            out["pins"] = arr();
            for (auto &m : dao.items("kind='post' AND state=0 AND id IN (SELECT target FROM qx_sq_edge WHERE "
                                     "kind='hubPost' AND val=?) AND INSTR(doc,?)>0 ORDER BY id DESC LIMIT 5",
                                     {to_string(hid), "\"top\":true"}))
            {
                auto d = parse(m.doc);
                if (!visible(m, d))
                    continue;
                V pin;
                pin["id"] = Json::Int64(m.id);
                pin["body"] = d["body"];
                out["pins"].append(pin);
            }
        }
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
            if (num(d, "hub") && !hid && filters["hubHide"].count(to_string(num(d, "hub"))))
                continue;
            if (channel == "fine" && d["fine"] != true)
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
            if (hid && d["top"] == true)
                score += 1000000;
            if (personal)
            {
                score = heat + interests[text(d, "category")] + config["fresh"].asInt() / (1 + hours);
                if (num(d, "hub") && member(text(room(num(d, "hub")), "role")))
                    score += config["interest"].asInt();
                if (filters["follow"].count(author))
                    score += config["follow"].asInt();
                if (filters["view"].count(id))
                    score -= 25;
            }
            for (auto &t : d["tags"])
            {
                if (d["sealed"] != true && d["private"] != true)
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
        if (op == "list" && kind == "hubMembers")
            return roster(id, out);
        if (op != "list")
            check(!text(b, "reason", 300).empty());
        if (op == "hubOps")
        {
            auto m = dao.item(id, true);
            auto h = parse(m.doc);
            if (kind == "resolve")
            {
                check(m.kind == "appeal");
                check(m.state == 0, 409);
                dao.exec("UPDATE qx_sq_item SET state=2 WHERE id=?", {key});
                V n;
                n["type"] = "系统";
                n["from"] = m.owner;
                n["message"] = "申诉处理结果 · " + text(b, "reason", 300);
                dao.add({0, "notice", m.owner, 0, now, 0, encode(n)});
            }
            else
            {
                check(m.kind == "hub");
                if (kind == "official" || kind == "promote")
                    h[kind] = b["on"] == true;
                else if (kind == "mod")
                {
                    auto role = dao.edge(target, "hubRole", key);
                    check(role == "mod" || role == "member");
                    dao.put({target, "hubRole", key, b["on"] == true ? "mod" : "member", now});
                }
                else if (kind == "transfer")
                {
                    check(!target.empty() && target != m.owner && member(dao.edge(target, "hubRole", key)));
                    dao.put({m.owner, "hubRole", key, "member", now});
                    dao.put({target, "hubRole", key, "owner", now});
                    dao.exec("UPDATE qx_sq_item SET owner=? WHERE id=?", {target, key});
                }
                else
                {
                    check(kind == "freeze" || kind == "approve");
                    dao.exec("UPDATE qx_sq_item SET state=? WHERE id=?", {kind == "freeze" ? "2" : "0", key});
                }
                dao.exec("UPDATE qx_sq_item SET doc=? WHERE id=?", {encode(h), key});
            }
        }
        else if (op == "config")
        {
            auto c = b["config"];
            check(c.isObject());
            V next;
            for (auto k : {"words", "categories", "featured", "hidden"})
                next[k] = strings(c[k], k == string("words") ? 100 : 40, 60);
            check(!next["categories"].empty());
            for (auto k : {"hubLimit", "signXp", "hubReview"})
                next[k] = c.isMember(k) ? c[k] : config[k];
            check(num(next, "hubLimit") <= 50 && num(next, "signXp") <= 50 && next["hubReview"].isBool());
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
                        serialNotice(dao.item(m.parent), m.owner);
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
                log["signXp"] = config["signXp"];
                log["hubLimit"] = config["hubLimit"];
                log["hubReview"] = config["hubReview"];
                log["tips"] = config["tips"];
                log["tipCap"] = config["tipCap"];
                log["tipPrices"] = config["tipPrices"];
            }
            if (op == "hubOps")
                log["on"] = b["on"];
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
        if (kind == "topics")
        {
            auto result = directory(b, out);
            out["rows"] = result["topics"];
            for (auto &row : out["rows"])
            {
                row["kindName"] = "topics";
                row["owner"] = row["tag"];
                row["state"] = 0;
                row["featured"] = has(config["featured"], row["tag"].asString());
            }
            return out;
        }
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
        check(set<string>{"post", "comment", "report", "audit", "pending", "tip", "hub", "hubLog", "appeal"}.count(
            kind));
        auto clause = kind == "pending" ? "state=1 AND kind IN ('post','comment')" : string("kind='") + kind + "'";
        for (auto &m : dao.items(
                 clause + " AND id<? AND (INSTR(doc,?)>0 OR INSTR(owner,?)>0 OR id=?) ORDER BY id DESC LIMIT 30",
                 {to_string(num(b, "before", INT64_MAX)), q, q,
                  q.find_first_not_of("0123456789") == string::npos && !q.empty() ? q : "0"}))
        {
            V x = parse(m.doc);
            x["id"] = Json::Int64(m.id);
            x["kindName"] = m.kind;
            if (m.kind == "hub")
            {
                x["members"] = Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge WHERE kind='hubRole' AND "
                                                     "target=? AND val IN ('owner','mod','member')",
                                                     {to_string(m.id)}));
                x["posts"] =
                    Json::Int64(dao.count("SELECT COUNT(*) FROM qx_sq_edge e JOIN qx_sq_item p ON p.id=e.target "
                                          "WHERE e.kind='hubPost' AND e.val=? AND p.state=0",
                                          {to_string(m.id)}));
            }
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
