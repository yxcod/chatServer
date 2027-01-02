#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "NodePlan.h"
#include "AdminService.h"
#include "NodeLinks.h"
#include "SingleNode.h"
#include "AccessPolicy.h"
#include "MediaAccessDao.h"
#include "MediaStorage.h"
#include "ImageThumbnail.h"
#include "UserLoginService.h"
#include "GroupMemberDao.h"
#include "AdminAuth.h"
#include "LoginRegion.h"
#include "SafetyMode.h"
#include "PasswordRecovery.h"
#include "EncryptUtil.h"
#include "AdminDao.h"
#include "PointsDao.h"
#include "PointsService.h"
#include "GameOpsModel.h"
#include "ThemePackStore.h"
#include "EffectPackStore.h"
#include "SparkService.h"
#include "SystemNoticeService.h"
#include "PlanService.h"
#include "CircleService.h"
#include "SquareService.h"
#include "FlashService.h"
#include "DriveService.h"
#include <trantor/utils/ConcurrentTaskQueue.h>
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
// Admin commands and cleanup batches run on the single admin executor.
AdminSafetyModel safety;
SafetyChallenge challenge;
std::string keyPath;
LoginRegion regions;
std::mutex statusMutex;
Value publicStatus;
bool cleanupError = false;
unsigned cleanupTable = 0;
void publishSafety()
{
    Value data;
    data["generation"] = Json::UInt64(safety.generation);
    data["proof"] = safety.proof;
    data["blocked"] = safety.phase != 0;
    std::lock_guard<std::mutex> lock(statusMutex);
    publicStatus = data;
}
Value statusSnapshot()
{
    std::lock_guard<std::mutex> lock(statusMutex);
    return publicStatus;
}
void cleanup()
{
    if (safety.phase != 2) return;
    try {
        if (!AdminDao::clearChatBatch(cleanupTable)) {
            worker->runAfter(0.05, cleanup);
            return;
        }
        auto done = safety;
        done.phase = 1;
        if (!AdminDao::transition(safety, done, {"", "safetyCleared", "system", "", "", nowMs()}))
            throw std::runtime_error("Cleanup state conflict");
        safety = done;
        cleanupError = false;
    } catch (...) {
        cleanupError = true;
        LOG_ERROR << "Chat cleanup stopped; safety lock retained";
    }
}
void safetyFields(Value &out)
{
    out["phase"] = safety.phase;
    out["generation"] = Json::UInt64(safety.generation);
    out["cleanupError"] = cleanupError;
}
void safetyCommand(const std::string &action, const Value &q, const std::string &cookie)
{
    const auto now = nowMs();
    if (action == "safetyStatus") return;
    if (action == "safetyStart") {
        if (safety.phase != 0 || !challenge.consume(cookie, field(q, "ticket"))) throw 409;
        AdminSafetyModel next;
        next.phase = 2;
        next.generation = (std::max)(now, safety.generation + 1);
        try { next.proof = signGeneration(keyPath, next.generation); }
        catch (...) { throw 424; }
        if (!safetyGate.close()) throw 503;
        try {
            if (!AdminDao::transition(safety, next, {"", "safetyStart", owner, "", "", now}))
                throw 409;
        } catch (...) {
            // A connection failure during COMMIT can leave the result uncertain.
            // Never reopen unless MySQL confirms that the lock did not commit.
            safety = AdminDao::safety();
            publishSafety();
            if (safety.phase == 0) safetyGate.open();
            else {
                ChatWSServer::disconnectForSafety();
                cleanupError = safety.phase == 2;
            }
            throw;
        }
        safety = next;
        publishSafety();
        cleanupError = false;
        cleanupTable = 0;
        ChatWSServer::disconnectForSafety();
        worker->queueInLoop(cleanup);
        return;
    }
    if (action == "safetyRetry") {
        if (!cleanupError || safety.phase != 2) throw 409;
        safety = AdminDao::safety();
        cleanupError = false;
        cleanupTable = 0;
        worker->queueInLoop(cleanup);
        return;
    }
    if (action != "safetyPrepare" && action != "safetyStop") throw 400;
    challenge = {};
    while (!failures.empty() && failures.front() + 300000 < now) failures.pop_front();
    if (failures.size() >= 6) throw 429;
    const auto pwd = field(q, "password");
    if (pwd.empty() || pwd.size() > 512 ||
        !passwordMatches(pwd, field(config, "salt"), field(config, "hash"))) {
        failures.push_back(now);
        AdminDao::event({"", "safetyDenied", owner, "", "", now});
        throw 422;
    }
    if (action == "safetyPrepare") {
        if (safety.phase != 0) throw 409;
        challenge = {randomSession(), cookie, SafetyChallenge::Clock::now()};
        return;
    }
    if (safety.phase != 1) throw 409;
    auto next = safety;
    next.phase = 0;
    if (!AdminDao::transition(safety, next, {"", "safetyStop", owner, "", "", now})) throw 409;
    safety = next;
    publishSafety();
    safetyGate.open();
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
    v["lastLoginRegion"] = a.lastLoginRegion;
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
        if (e.kind == "login" && e.result == 100) row["loginRegion"] = e.loginRegion;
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
Value submitReport(const Value &q, const std::string &actor, Millis now)
{
    require(q.isObject() && !actor.empty() && q.size() == 3 && q["description"].isString());
    const auto target = field(q, "target"), category = field(q, "category"), text = field(q, "description");
    static const std::set<std::string> categories = {
        "色情低俗", "欺诈骗钱", "骚扰辱骂", "违法违规", "冒充他人", "其他"
    };
    require(!target.empty() && target.size() <= 200 && target != actor && categories.count(category) &&
            text.size() <= 800 && target.find(char(0)) == std::string::npos &&
            text.find(char(0)) == std::string::npos);
    const auto result = AdminDao::submitReport(actor, target, category, text, now);
    Value out;
    switch (result) {
        case ReportResult::accepted: out["code"] = 100; break;
        case ReportResult::duplicate: out["code"] = 409; break;
        case ReportResult::limited: out["code"] = 429; break;
        default: out["code"] = 404;
    }
    return out;
}

Value reportPage(bool reviewed, int offset)
{
    const auto page = AdminDao::reports(reviewed, offset);
    Value out;
    out["total"] = page.total;
    out["reportCount"] = reviewed ? AdminDao::pendingReports() : page.total;
    out["rows"] = Value(Json::arrayValue);
    for (const auto &r : page.rows)
    {
        Value row;
        row["id"] = r.id;
        row["targetId"] = r.targetId;
        row["target"] = r.target;
        row["reporter"] = r.reporter;
        row["category"] = r.category;
        row["description"] = r.description;
        row["created"] = Json::UInt64(r.created);
        row["decision"] = r.decision;
        row["reviewer"] = r.reviewer;
        row["reason"] = r.reason;
        row["reviewed"] = Json::UInt64(r.reviewed);
        row["expires"] = Json::UInt64(r.expires);
        out["rows"].append(row);
    }
    return out;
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
        challenge = {};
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
        challenge = {};
        session.clear();
        AdminDao::event({"", "signout", owner, "", "", now});
        return reply(cb, 200, out, "; Max-Age=0");
    }
    if (action != "me" && q["interactive"] == true)
        idleUntil = now + 1800000;
    if (action.rfind("safety", 0) == 0) {
        safetyCommand(action, q, cookie);
        safetyFields(out);
        if (action == "safetyPrepare") out["ticket"] = challenge.token;
        return reply(cb, 200, out);
    }
    if (action == "me" || action == "overview" || action == "pulse") safetyFields(out);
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
        const auto store = media::storage().status();
        out["mediaDisk"] = store.active;
        out["mediaAvailable"] = Json::UInt64(store.available);
        out["mediaBlocked"] = store.blocked;
        out["mediaSpoolLow"] = store.spoolLow;
        out["mediaOffline"] = store.missing;
        // Keep the existing dashboard available during a staged database rollout.
        try { out["reportCount"] = AdminDao::pendingReports(); }
        catch (const sql::SQLException &error) {
            if (error.getErrorCode() != 1146) throw;
            out["reportCount"] = 0;
        }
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
    if (action == "square") {
        if (safety.phase != 0) throw 423;
        return reply(cb,200,square::Service::handle(q,owner,true));
    }
    if (action == "driveProducts") {
        if (safety.phase != 0) throw 423;
        return reply(cb,200,drive::Service::manageProducts(q,owner));
    }
    if (action == "games") {
        if (safety.phase != 0) throw 423;
        return reply(cb,200,livegames::handle(q,owner));
    }
    if (action == "points") {
        const auto op = field(q, "op");
        if (safety.phase != 0 && op != "list" && op != "catalogList" &&
            op != "packScan" && op != "packPreview") throw 423;
        return reply(cb,200,points::PointsService::handle(q,"",owner));
    }
    if (action == "reports")
    {
        require(q["reviewed"].isBool());
        out = reportPage(q["reviewed"].asBool(), offset);
    }
    else if (action == "users" || action == "detail")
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
    else if (action == "ban" || action == "unban" || action == "kick" ||
             action == "banReport" || action == "dismissReport")
    {
        const auto reason = field(q, "reason"), version = field(q, "version");
        require(!id.empty() && !version.empty() && reason.size() <= 240 &&
                reason.find_first_not_of(" \n\r\t") != std::string::npos);
        const bool reviewing = action == "banReport" || action == "dismissReport";
        const auto reportId = field(q, "reportId");
        require(reviewing ? access_policy::positiveId(reportId) != 0 : !q.isMember("reportId"));
        const std::string kind = action == "banReport" ? "ban" : action;
        Millis until = 0;
        if (kind == "ban")
        {
            require(q["minutes"].isInt());
            int duration = q["minutes"].asInt();
            require(duration >= 0 && duration <= 5256000 && (duration || q["permanent"] == true));
            if (duration)
                until = now + Millis(duration) * 60000;
        }
        const auto target = AdminDao::change(id, version, {"", kind, owner, "", reason, now, until}, reportId);
        if (target.empty())
            throw 409;
        if (kind == "ban") PasswordRecovery::instance().cancel(target);
        if (kind == "ban" || kind == "kick")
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

Json::Value safetyStatus() { return statusSnapshot(); }

void activity(const std::string &account)
{
    if (!worker || account.empty())
        return;
    std::lock_guard<std::mutex> lock(activityLock);
    if (pending.size() < 50000)
        pending[account] = nowMs();
}
void recordLogin(const std::string &account, int code, const std::string &peer,
                 const std::string &forwarded)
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
    const auto address = code == 100 ? loginAddress(peer, forwarded) : std::string{};
    worker->queueInLoop([account, code, address, at = nowMs()] {
        --queued;
        try
        {
            AdminDao::event({"", "login", "app", account, "", at, 0, code, 0, regions.lookup(address)});
        }
        catch (...)
        {
            LOG_ERROR << "App login event write failed";
        }
    });
}

namespace {
bool allowMedia(const drogon::HttpRequestPtr& req, const std::string& actor,
                const std::string& owner, const std::string& name, int kind)
{
    if (!access_policy::safeSegment(owner) || !access_policy::safeSegment(name)) return false;
    static const char* roots[] = {"./imageData", "./audioData", "./videoData", "./fileData"};
    const auto file = media::storage().find(std::filesystem::path(roots[kind-2]) / owner / name);
    if (file.empty()) return false;
    req->attributes()->insert("authorized-media", file);
    if (api::thumbnail::isPrivate(api::thumbnail::version(file),file)) {
        if (!cluster::plan.core) {
            Json::Value check;
            check["actor"]=actor; check["owner"]=owner; check["name"]=name; check["kind"]=kind;
            req->attributes()->insert("private-check", check);
        } else if (!ChatWSServer::mayReadPrivate(actor,owner,name,kind)) return false;
        req->attributes()->insert("private-media", true);
        return true;
    }
    return MediaAccessDao().mayRead(actor, owner, name, kind);
}

bool allowRequest(const drogon::HttpRequestPtr& req, const std::string& actor)
{
    const auto& path = req->path();
    if (actor.empty() || !access_policy::protectedRoute(path)) return false;
    if (path == "/api/transfer")
        return req->getParameter("userName") == actor && req->getParameter("privacy") != "1";
    if (const auto field = access_policy::actorField(path)) {
        const auto body = req->getJsonObject();
        if (!body || !body->isObject() || !(*body)[field].isString() ||
            (*body)[field].asString() != actor) return false;
    }
    if (path == "/api/group/getGroupMember" || path == "/api/group/updateGroupInfo") {
        const auto body = req->getJsonObject();
        if (!body || !body->isObject() || !(*body)["groupId"].isUInt64()) return false;
        const auto id = (*body)["groupId"].asUInt64();
        if (!id || id > 2147483647u) return false;
        const auto role = GroupMemberDao().getActiveMemberRole(id, actor);
        return role && (path == "/api/group/getGroupMember" || *role >= 1);
    }
    if (path.rfind("/api/group/resource/",0)==0 && path != "/api/group/resource/delete")
        return req->getParameter("userName") == actor;
    if (path == "/api/audio/transcribe") {
        const auto body = req->getJsonObject();
        return body && body->isObject() && (*body)["ownerId"].isString() &&
            (*body)["audioName"].isString() &&
            allowMedia(req, actor, (*body)["ownerId"].asString(), (*body)["audioName"].asString(), 3) &&
            !req->attributes()->get<bool>("private-media");
    }
    // Retired generic transfer handlers cannot enforce resource ACLs.
    if (path.rfind("/api/bigFile/", 0)==0) return false;
    struct Media { const char* prefix; const char* field; int type; };
    static constexpr Media media[] = {
        {"/api/image/", "imageName", 2}, {"/api/audio/", "audioName", 3},
        {"/api/video/", "videoName", 4}, {"/api/file/", "fileName", 5}
    };
    for (const auto& m : media) {
        if (path.rfind(m.prefix, 0)!=0) continue;
        const auto owner = req->getParameter("userName");
        const auto name = req->getParameter(m.field);
        if (!access_policy::safeSegment(owner) || !access_policy::safeSegment(name)) return false;
        if (path == std::string(m.prefix)+"download")
            return allowMedia(req, actor, owner, name, m.type);
        if (path != std::string(m.prefix)+"upload") return false;
        if (actor == owner) return true;
        const auto id = access_policy::groupNumber(owner);
        return m.type == 2 && id && name.rfind("head_",0)==0 &&
            GroupMemberDao().getActiveMemberRole(id,actor).value_or(0) >= 1;
    }
    return true;
}
// Self-schedule after completion: never overlap a settlement with its successor.
void runBatch(trantor::EventLoop* loop, bool plansOnly)
{
    bool full = false;
    try {
        if (plansOnly) {
            full = plans::PlanService::tick();
            if (full) ++single_node::stats.planBatches;
        } else {
            ChatWSServer::notifySystemNotices(points::PointsDao::expire(&full));
            if (full) ++single_node::stats.giftBatches;
        }
    } catch (...) {
        full = false;
        LOG_ERROR << (plansOnly ? "Plan reminders failed" : "Points settlement failed")
                  << "; check database and system_notice.sql";
    }
    loop->runAfter(full ? 0.25 : 15.0, [loop, plansOnly] { runBatch(loop, plansOnly); });
}
}

void install()
{
    // Load even if the admin listener is disabled. Restarting cannot lift a lock.
    safety = AdminDao::safety();
    if (cluster::plan.core && safety.phase != 0) safetyGate.close();
    publishSafety();
    using namespace drogon;
    (void)media::storage(); // Outlive the monitoring thread during shutdown.
    static trantor::EventLoopThread storageWorker("media-monitor");
    storageWorker.run();
    auto checkStorage = [] {
        try {
            media::storage().monitor([](const media::Event& e) {
                AdminDao::event({"",e.kind,"ChatServer","",e.reason,static_cast<Millis>(e.time)});
            });
        } catch (...) { LOG_ERROR << "Media volume check or audit failed; retry scheduled"; }
    };
    storageWorker.getLoop()->runEvery(1800.0, [] {
        try { media::storage().expireTransfers(); }
        catch (...) { LOG_WARN << "Transfer staging cleanup deferred"; }
    });
    storageWorker.getLoop()->queueInLoop(checkStorage);
    storageWorker.getLoop()->runEvery(15.0,checkStorage);
    app().registerHandler("/api/media/capacity", [](const HttpRequestPtr& req, Callback&& cb) {
        const auto data = req->getJsonObject();
        if (!data || !data->isObject() || !(*data)["bytes"].isUInt64() ||
            (*data)["bytes"].asUInt64() > 302ULL*1024*1024) {
            reply(cb,400,Value()); return;
        }
        const bool ok = media::storage().canReceive((*data)["bytes"].asUInt64());
        Value result;
        result["code"] = ok ? 100 : 507;
        if (!ok) result["message"] = media::fullMessage;
        reply(cb,ok ? 200 : 507,result);
    }, {Post});
    if (cluster::plan.core) {
        static trantor::EventLoopThread settlement;
        settlement.run();
        settlement.getLoop()->runEvery(30.0, [] {
            try { flash::Service::collect(); }
            catch (...) { LOG_ERROR << "Flash expiry sweep failed; verify flash.sql"; }
        });
        settlement.getLoop()->queueInLoop([] { runBatch(settlement.getLoop(), false); });
        static trantor::EventLoopThread planLoop;
        planLoop.run();
        planLoop.getLoop()->runAfter(15.0, [] { runBatch(planLoop.getLoop(), true); });
    }
    if (cluster::plan.media) {
        static trantor::EventLoopThread driveLoop;
        driveLoop.run();
        driveLoop.getLoop()->runEvery(60.0, [] {
            try { drive::Service::collect(); drive::Service::migrate(); }
            catch (...) { LOG_ERROR << "Drive cleanup failed; check drive.sql"; }
        });
    }
    app().registerHandler("/api/drive", [](const HttpRequestPtr &req, Callback &&cb) {
        // Bound password derivation and SQL work; retain the request's admission lease.
        static trantor::ConcurrentTaskQueue driveWorkers(3,"drive-api");
        static std::atomic<int> pendingDrive{0};
        if (req->body().size()>32768 || ++pendingDrive>32) {
            const bool large=req->body().size()>32768;
            if (!large) --pendingDrive;
            Value error; error["code"]=large?400:429;
            return reply(cb,200,error);
        }
        driveWorkers.runTaskInQueue([req,done=std::move(cb)] {
            Value data;
            try {
                auto b=req->getJsonObject();
                require(b && b->isObject());
                const auto actor=req->attributes()->get<std::string>("verified-actor");
                data=drive::Service::handle(*b,actor,req->getHeader("X-Drive-Grant"),
                    req->attributes()->get<std::string>("verified-session"));
                if(data["code"].asInt()==440) ChatWSServer::revokeAccount(actor);
            } catch(int status){data["code"]=status;}
            catch(...){data["code"]=503; LOG_ERROR << "Drive operation unavailable";}
            --pendingDrive;
            reply(done,200,data);
        });
    }, {Post});
    app().registerHandler("/api/flash", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 65536);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = flash::Service::handle(
                *body, req->attributes()->get<std::string>("verified-actor"));
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Flash operation failed; verify flash.sql";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/square", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 600000);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = square::Service::handle(
                *body, req->attributes()->get<std::string>("verified-actor"));
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Square operation failed; verify square.sql";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/circle", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 65536);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = circle::CircleService::handle(
                *body, req->attributes()->get<std::string>("verified-actor"));
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Circle operation failed; verify circle.sql";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/plan", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 1200000);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = plans::PlanService::handle(
                *body, req->attributes()->get<std::string>("verified-actor"));
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Plan operation failed; verify plan.sql";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/system/notices", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 1024);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = notices::SystemNoticeService::handle(
                *body, req->attributes()->get<std::string>("verified-actor"));
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Cannot load system notices; verify system_notice.sql";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/games/content", [](const HttpRequestPtr &req, Callback &&cb) {
        try {
            require(req->body().size() <= 1024);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            reply(cb,200,livegames::handle(*body));
        } catch (int status) { Value v; v["code"]=status; reply(cb,status,v); }
        catch (...) { Value v; v["code"]=503; reply(cb,503,v); }
    }, {Post});
    app().registerHandler("/api/points", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 4096);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = points::PointsService::handle(*body,req->attributes()->get<std::string>("verified-actor"));
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Points operation failed";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/spark", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 4096);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            const auto actor = req->attributes()->get<std::string>("verified-actor");
            const auto result = spark::handleApi(*body, actor);
            data = result.response;
            if (result.notifyPeer && !result.peerId.empty()) {
                ChatWSServer::notifySparkEvent(result.peerId, result.peerEvent);
            }
        } catch (int status) { data["code"]=status; }
        catch (...) {
            LOG_ERROR << "Spark operation failed";
            data["code"]=503;
        }
        reply(cb,200,data);
    }, {Post});
    app().registerHandler("/api/star-shop/pack/file", [](const HttpRequestPtr &req, Callback &&cb) {
        const auto packId = req->getParameter("pack");
        const auto fileRel = req->getParameter("file");
        std::filesystem::path filePath;
        std::string mime;
        if (!theme_packs::resolveFile(packId, fileRel, filePath, mime)) {
            auto resp = HttpResponse::newHttpResponse();
            resp->setStatusCode(k404NotFound);
            return cb(resp);
        }
        auto resp = HttpResponse::newFileResponse(filePath.string(), "", CT_CUSTOM, mime, req);
        resp->addHeader("Cache-Control", "public, max-age=31536000, immutable");
        cb(resp);
    }, {Get});
    app().registerHandler("/api/star-shop/effect-pack/file", [](const HttpRequestPtr &req, Callback &&cb) {
        const auto packId = req->getParameter("pack");
        const auto fileRel = req->getParameter("file");
        std::filesystem::path filePath;
        std::string mime;
        if (!effect_packs::resolveFile(packId, fileRel, filePath, mime)) {
            auto resp = HttpResponse::newHttpResponse();
            resp->setStatusCode(k404NotFound);
            return cb(resp);
        }
        auto resp = HttpResponse::newFileResponse(filePath.string(), "", CT_CUSTOM, mime, req);
        resp->addHeader("Cache-Control", "public, max-age=31536000, immutable");
        cb(resp);
    }, {Get});
    app().registerHandler("/api/report/submit", [](const HttpRequestPtr &req, Callback &&cb) {
        Value data;
        try {
            require(req->body().size() <= 4096);
            const auto body = req->getJsonObject();
            require(body != nullptr);
            data = submitReport(*body, req->attributes()->get<std::string>("verified-actor"), nowMs());
        } catch (int) {
            data["code"] = 400;
        } catch (...) {
            LOG_ERROR << "Cannot store user report; check user_report migration";
            data["code"] = 503;
        }
        reply(cb, 200, data);
    }, {Post});
    app().registerHandler("/api/safety/status", [](const HttpRequestPtr &, Callback &&cb) {
        reply(cb, 200, statusSnapshot());
    }, {Post});
    app().registerPreHandlingAdvice([](const HttpRequestPtr &req, AdviceCallback &&reject,
                                       AdviceChainCallback &&proceed) {
        if (req->path() == cluster::privatePath || req->path() == cluster::gamePath)
            return proceed(); // private handlers authenticate the peer separately
        if (!cluster::plan.serves(req->path())) return reject(cluster::failure(404));
        if (!cluster::plan.core && req->path() != "/hello") {
            try {
                auto lock = cluster::mediaAdmission();
                if (!lock) return reject(cluster::failure(503));
                req->attributes()->insert("db-lease",lock);
            } catch (...) { return reject(cluster::failure(503)); }
        }
        if (req->path() == "/api/safety/status" ||
            (req->path() == "/api/admin/v1" && req->localAddr().toPort() == 5556))
            return proceed();
        auto lease = safetyGate.enter();
        if (!lease) {
            auto state = statusSnapshot();
            state["code"] = 107;
            auto resp = HttpResponse::newHttpJsonResponse(state);
            if (req->path() != "/api/user/login") resp->setStatusCode(static_cast<HttpStatusCode>(423));
            resp->addHeader("Cache-Control", "no-store");
            return reject(resp);
        }
        // WebSocket upgrade handlers separately verify the chat bearer or one-time game grant.
        if (!access_policy::anonymous(req->path()) && req->path() != "/api/chat" &&
            req->path() != "/api/game") {
            int status = 401;
            try {
                const auto actor = UserLoginService().authenticatedAccount(req);
                if (actor) {
                    status = 403;
                    if (allowRequest(req, *actor)) {
                        req->attributes()->insert("verified-actor", *actor);
                        status = 0;
                    }
                }
            } catch (...) { status = 403; }
            if (status) {
                Json::Value error;
                error["code"] = status;
                auto response = HttpResponse::newHttpJsonResponse(error);
                response->setStatusCode(static_cast<HttpStatusCode>(status));
                response->addHeader("Cache-Control", "no-store");
                return reject(response);
            }
        }
        req->attributes()->insert("app-lease", lease);
        if (req->attributes()->find("private-check"))
            return cluster::verifyPrivate(req->attributes()->get<Value>("private-check"),
                                          std::move(reject), std::move(proceed));
        proceed();
    });
    app().registerPostHandlingAdvice([](const HttpRequestPtr &req, const HttpResponsePtr &) {
        req->attributes()->erase("app-lease");
        req->attributes()->erase("db-lease");
    });
    if (!cluster::plan.core) return;
    auto path = std::getenv("BIGCHAT_ADMIN_CONFIG");
    if (!path || !*path)
        return;
    keyPath = (std::filesystem::path(path).parent_path() / "safety-signing.pem").string();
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
    if (!regions.open(std::filesystem::path(path).parent_path()))
        LOG_WARN << "Login regions: missing or invalid ip2region_v4.xdb or ip2region_v6.xdb";
    static trantor::EventLoopThread executor("admin");
    executor.run();
    worker = executor.getLoop();
    if (safety.phase == 2) worker->queueInLoop(cleanup);
    worker->queueInLoop(maintenance);
    worker->runEvery(15.0, maintenance);
    drogon::app().addListener("127.0.0.1", 5556);
    drogon::app().registerHandler(
        "/api/admin/v1",
        [](const drogon::HttpRequestPtr &req, Callback &&cb) {
            if (req->localAddr().toPort() != 5556 || req->peerAddr().toIp() != "127.0.0.1" ||
                req->getHeader("origin") != origin || req->getHeader("x-bigchat-admin") != "1" ||
                req->body().size() > 65536)
                return reply(cb, 403, Value());
            auto q = req->getJsonObject();
            if (!q || !q->isObject() || (req->body().size() > 16384 && (*q)["action"] != "games"))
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
