#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "AdminService.h"
#include "AdminAuth.h"
#include "PasswordRecovery.h"
#include "EncryptUtil.h"
#include "AdminDao.h"
#include "ChatManageController.h"
#include "Logger.h"
#include <trantor/net/EventLoopThread.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif
#if __has_include("AdminBuild.generated.h")
#include "AdminBuild.generated.h"
#endif
#ifndef ADMIN_REVISION
#define ADMIN_REVISION "unknown"
#endif

namespace consoleapp
{
namespace
{
using Value = Json::Value;
using Callback = std::function<void(const drogon::HttpResponsePtr &)>;
Millis nowMs()
{
    return Logger::GetInstance().getcurrentTime();
}
const Millis started = nowMs();
Value config;
std::string owner, origin, session;
Millis idleUntil = 0, ends = 0;
std::deque<Millis> failures;
std::atomic<int> queued{0};
trantor::EventLoop *worker = nullptr;
std::mutex activityLock;
std::map<std::string, Millis> pending;
void reply(const Callback &cb, int status, const Value &data, const std::string &cookie = "")
{
    auto resp = drogon::HttpResponse::newHttpJsonResponse(data);
    resp->setStatusCode(static_cast<drogon::HttpStatusCode>(status));
    resp->addHeader("Cache-Control", "no-store");
    if (!cookie.empty())
        resp->addHeader("Set-Cookie",
                        "__Host-bigchat=" + cookie + "; Path=/; Secure; HttpOnly; SameSite=Strict");
    cb(resp);
}
std::string field(const Value &q, const char *key)
{
    return q[key].isString() ? q[key].asString() : "";
}
void require(bool ok)
{
    if (!ok)
        throw 400;
}
Value accountJson(const Account &a, const std::vector<std::string> &names)
{
    Value v;
    v["id"] = a.id;
    v["uid"] = a.userId;
    v["account"] = a.name;
    v["nick"] = a.nick;
    v["state"] = a.state;
    v["version"] = a.version;
    v["online"] = std::binary_search(names.begin(), names.end(), a.name);
    v["region"] = a.region;
    v["signature"] = a.signature;
    v["created"] = Json::UInt64(a.created);
    v["last"] = Json::UInt64(a.last);
    v["lastLogin"] = Json::UInt64(a.lastLogin);
    v["expires"] = Json::UInt64(a.ban.expires);
    v["reason"] = a.ban.reason;
    v["friends"] = a.friends;
    v["groups"] = a.groups;
    return v;
}
Value eventsJson(const Page<AdminEventModel> &page)
{
    Value v;
    v["total"] = page.total;
    v["rows"] = Value(Json::arrayValue);
    for (const auto &e : page.rows)
    {
        Value row;
        row["id"] = e.id;
        row["kind"] = e.kind;
        row["actor"] = e.actor;
        row["account"] = e.account;
        row["reason"] = e.reason;
        row["code"] = e.result;
        row["at"] = Json::UInt64(e.at);
        row["expires"] = Json::UInt64(e.expires);
        v["rows"].append(row);
    }
    return v;
}
void performance(Value &v)
{
    v["revision"] = ADMIN_REVISION;
    v["built"] = __DATE__ " " __TIME__;
    v["started"] = Json::UInt64(started);
    std::error_code error;
    auto disk = std::filesystem::space(".", error);
    if (!error)
    {
        v["diskFree"] = Json::UInt64(disk.available);
        v["diskTotal"] = Json::UInt64(disk.capacity);
    }
#ifdef _WIN32
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem))
        v["memory"] = static_cast<int>(mem.dwMemoryLoad);
    FILETIME idle, kernel, user;
    auto ticks = [](FILETIME t) { return (Millis(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    static Millis oldIdle = 0, oldTotal = 0;
    if (GetSystemTimes(&idle, &kernel, &user))
    {
        const auto all = ticks(kernel) + ticks(user);
        if (oldTotal && all > oldTotal)
            v["cpu"] = static_cast<int>(100 - 100 * (ticks(idle) - oldIdle) / (all - oldTotal));
        oldIdle = ticks(idle);
        oldTotal = all;
    }
#endif
}
void maintenance()
{
    const auto now = nowMs();
    static Millis lastMinute = 0, pruned = 0;
    const auto minute = now - now % 60000;
    std::map<std::string, Millis> batch;
    try
    {
        PasswordRecovery::instance().removeExpired();
        AdminDao::expire(now);
        {
            std::lock_guard<std::mutex> lock(activityLock);
            pending.swap(batch);
        }
        if (!batch.empty() || lastMinute != minute)
        {
            AdminDao::flush(batch, {lastMinute == minute ? 0 : minute,
                                    static_cast<int>(ChatWSServer::onlineAccounts().size())});
            lastMinute = minute;
        }
        batch.clear();
        if (now - pruned > 3600000)
        {
            AdminDao::prune(now);
            pruned = now;
        }
    }
    catch (...)
    {
        std::lock_guard<std::mutex> lock(activityLock);
        pending.merge(batch);
        LOG_ERROR << "Admin maintenance failed; verify database migration";
    }
}
void handle(const Value &q, const std::string &cookie, const Callback &cb)
{
    const auto now = nowMs();
    const auto action = field(q, "action");
    Value out(Json::objectValue);
    out["name"] = owner;
    out["now"] = Json::UInt64(now);
    if (action == "login")
    {
        while (!failures.empty() && failures.front() + 300000 < now)
            failures.pop_front();
        if (failures.size() >= 6)
            throw 429;
        const auto pwd = field(q, "password");
        const auto step = now / 30000;
        Millis match = 0;
        for (Millis i = step - 1; i <= step + 1; ++i)
            if (equalSecret(totp(field(config, "key"), i), field(q, "otp")))
                match = i;
        const bool valid = pwd.size() <= 512 &&
                           passwordMatches(pwd, field(config, "salt"), field(config, "hash")) &&
                           owner == field(q, "name") && match;
        failures.push_back(now);
        if (!valid)
        {
            AdminDao::event({"", "denied", "-", "", "", now});
            throw 401;
        }
        auto fresh = randomSession();
        try
        {
            AdminDao::event({"", "signin", owner, "", "", now, 0, 0, match});
        }
        catch (const sql::SQLException &err)
        {
            if (err.getErrorCode() == 1062)
                throw 401;
            throw;
        }
        session = fresh;
        failures.clear();
        idleUntil = now + 1800000;
        ends = now + 28800000;
        return reply(cb, 200, out, session);
    }
    if (session.empty() || !equalSecret(cookie, session) || now >= idleUntil || now >= ends)
        throw 401;
    if (action == "logout")
    {
        session.clear();
        AdminDao::event({"", "signout", owner, "", "", now});
        return reply(cb, 200, out, "; Max-Age=0");
    }
    if (action != "me" && q["interactive"] == true)
        idleUntil = now + 1800000;
    const int page = q["page"].isInt() ? q["page"].asInt() : 1;
    require(page > 0 && page <= 100000000);
    const int offset = (page - 1) * 20;
    auto id = field(q, "id"), query = field(q, "query");
    require(query.size() <= 200 && id.size() <= 20 &&
            id.find_first_not_of("0123456789") == std::string::npos);
    if (action == "revealRecovery")
    {
        require(!query.empty() && !id.empty());
        const auto code = PasswordRecovery::instance().reveal(query, id);
        if (code.empty()) throw 410;
        AdminDao::event({"", "revealRecovery", owner, query, "", now});
        out["securityCode"] = code;
        return reply(cb, 200, out);
    }
    if (action == "recovery" || action == "me" || action == "pulse" || action == "overview")
    {
        const auto tick = PasswordRecovery::Clock::now();
        const auto records = PasswordRecovery::instance().list(tick);
        out["pendingCount"] = static_cast<int>(records.size());
        if (!records.empty()) out["latestAccount"] = records.front().account;
        if (action == "recovery")
        {
            out["rows"] = Value(Json::arrayValue);
            for (int i = offset; i < offset + 20 && i < static_cast<int>(records.size()); ++i)
            {
                const auto &record = records[i];
                Value row;
                row["account"] = record.account;
                row["id"] = std::to_string(record.serial);
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    record.expires - tick).count();
                row["expires"] = Json::UInt64(now + remaining);
                out["rows"].append(row);
            }
            return reply(cb, 200, out);
        }
    }
    if (action == "users" || action == "detail")
    {
        const bool detail = action == "detail";
        require(detail == !id.empty());
        const int state = q["state"].isInt() ? q["state"].asInt() : -1;
        require(state >= -1 && state <= 2);
        const auto names = ChatWSServer::onlineAccounts();
        const auto list = AdminDao::users(query, state, offset, id, q["online"] == true ? &names : nullptr);
        out["rows"] = Value(Json::arrayValue);
        out["total"] = list.total;
        for (const auto &a : list.rows)
            out["rows"].append(accountJson(a, names));
        if (detail)
        {
            if (list.rows.empty())
                throw 404;
            const auto &name = list.rows.front().name;
            out["history"] = eventsJson(AdminDao::events("penalty", name, 0));
            out["logins"] = eventsJson(AdminDao::events("login", name, 0));
            AdminDao::event({"", "view", owner, name, "", now});
        }
    }
    else if (action == "events")
    {
        const auto scope = field(q, "scope");
        require(scope == "audit" || scope == "login" || scope == "penalty");
        out = eventsJson(AdminDao::events(scope, query, offset));
    }
    else if (action == "resetPassword")
    {
        const auto version = field(q, "version"), reason = field(q, "reason");
        require(!id.empty() && !version.empty() && reason.size() <= 240 &&
                reason.find_first_not_of(" \n\r\t") != std::string::npos);
        OpenSslEncryptUtil encrypt;
        const auto salt = encrypt.generateSalt();
        const auto digest = encrypt.sha256Encrypt("123456", salt);
        // Keep new WebSocket authentication out until commit or rollback.
        std::unique_lock<std::shared_mutex> gate;
        std::string target;
        if (!AdminDao::resetPassword(id, version, {"", action, owner, "", reason, now}, digest, salt,
                [&](const std::string &account) {
                    target = account;
                    gate = ChatWSServer::tryLockOffline(account);
                    if (!gate) throw 423;
                    return true;
                }))
            throw 409;
        PasswordRecovery::instance().cancel(target);
    }
    else if (action == "ban" || action == "unban" || action == "kick")
    {
        const auto reason = field(q, "reason"), version = field(q, "version");
        require(!id.empty() && !version.empty() && reason.size() <= 240 &&
                reason.find_first_not_of(" \n\r\t") != std::string::npos);
        Millis until = 0;
        if (action == "ban")
        {
            require(q["minutes"].isInt());
            int duration = q["minutes"].asInt();
            require(duration >= 0 && duration <= 5256000 && (duration || q["permanent"] == true));
            if (duration)
                until = now + Millis(duration) * 60000;
        }
        const auto target = AdminDao::change(id, version, {"", action, owner, "", reason, now, until});
        if (target.empty())
            throw 409;
        if (action == "ban") PasswordRecovery::instance().cancel(target);
        if (action != "unban")
            ChatWSServer::revokeAccount(target);
    }
    else if (action == "overview" || action == "pulse")
    {
        out["online"] = static_cast<int>(ChatWSServer::onlineAccounts().size());
        performance(out);
        if (action == "overview")
        {
            auto stats = AdminDao::overview(midnight(now), now);
            out["total"] = stats.total;
            out["active"] = stats.active;
            out["recent"] = stats.recent;
            out["banned"] = stats.banned;
            out["deleted"] = stats.deleted;
            out["trend"] = Value(Json::arrayValue);
            out["history"] = Value(Json::arrayValue);
            for (auto n : stats.registrations)
                out["trend"].append(n);
            for (auto p : stats.history)
            {
                Value row;
                row["at"] = Json::UInt64(p.minute);
                row["count"] = p.online;
                out["history"].append(row);
            }
        }
    }
    else if (action != "me")
        throw 400;
    reply(cb, 200, out);
}
} // namespace

void activity(const std::string &account)
{
    if (!worker || account.empty())
        return;
    std::lock_guard<std::mutex> lock(activityLock);
    if (pending.size() < 50000)
        pending[account] = nowMs();
}
void recordLogin(const std::string &account, int code)
{
    if (!worker || account.empty() || account.size() > 200)
        return;
    if (code == 100)
        activity(account);
    if (++queued > 256)
    {
        --queued;
        LOG_WARN << "Admin event queue full";
        return;
    }
    worker->queueInLoop([account, code, at = nowMs()] {
        --queued;
        try
        {
            AdminDao::event({"", "login", "app", account, "", at, 0, code});
        }
        catch (...)
        {
            LOG_ERROR << "App login event write failed";
        }
    });
}

void install()
{
    auto path = std::getenv("BIGCHAT_ADMIN_CONFIG");
    if (!path || !*path)
        return;
    std::ifstream in(path);
    Json::CharReaderBuilder parser;
    std::string parseError;
    if (!in || !Json::parseFromStream(parser, in, &config, &parseError) || !config.isObject())
        throw std::runtime_error("Invalid admin configuration");
    owner = field(config, "name");
    origin = field(config, "origin");
    if (owner.empty() || owner.size() > 40 || origin.rfind("https://", 0) != 0 ||
        field(config, "key").size() != 32 || field(config, "salt").size() != 32 ||
        field(config, "hash").size() != 64)
        throw std::runtime_error("Incomplete admin configuration");
    static trantor::EventLoopThread executor("admin");
    executor.run();
    worker = executor.getLoop();
    worker->queueInLoop(maintenance);
    worker->runEvery(15.0, maintenance);
    drogon::app().addListener("127.0.0.1", 5556);
    drogon::app().registerHandler(
        "/api/admin/v1",
        [](const drogon::HttpRequestPtr &req, Callback &&cb) {
            if (req->localAddr().toPort() != 5556 || req->peerAddr().toIp() != "127.0.0.1" ||
                req->getHeader("origin") != origin || req->getHeader("x-bigchat-admin") != "1" ||
                req->body().size() > 4096)
                return reply(cb, 403, Value());
            auto q = req->getJsonObject();
            if (!q || !q->isObject())
                return reply(cb, 400, Value());
            if (++queued > 300)
            {
                --queued;
                return reply(cb, 503, Value());
            }
            worker->queueInLoop([q, cb = std::move(cb), cookie = req->getCookie("__Host-bigchat")] {
                --queued;
                try
                {
                    handle(*q, cookie, cb);
                }
                catch (int status)
                {
                    reply(cb, status, Value());
                }
                catch (...)
                {
                    LOG_ERROR << "Admin request failed";
                    reply(cb, 500, Value());
                }
            });
        },
        {drogon::Post});
}
} // namespace consoleapp
