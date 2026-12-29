#include "NodeLinks.h"
#include "NodePlan.h"
#include <drogon/WebSocketController.h>
#include "AdminAuth.h"
#include "AdminDao.h"
#include "SafetyMode.h"
#include <drogon/HttpClient.h>
#include <drogon/WebSocketClient.h>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace cluster {
using namespace drogon;
namespace {
bool peer(const HttpRequestPtr& req, const Endpoint& from, const std::string& key) {
    return !key.empty() && req->localAddr().toPort()==plan.local.port &&
        req->peerAddr().toIp()==from.ip && consoleapp::equalSecret(key,req->getHeader("x-qx-link"));
}
bool allowed(const HttpRequestPtr& req) {
    const auto& path=req->path();
    if (path==gamePath)
        return !plan.core && plan.game && peer(req,plan.primary,plan.gameKey);
    if (path==privatePath)
        return plan.core && !plan.media && peer(req,plan.files,plan.mediaKey);
    return plan.serves(path);
}
std::string encode(const Json::Value& v) {
    Json::StreamWriterBuilder writer;
    writer["indentation"]="";
    return Json::writeString(writer,v);
}
Json::Value decode(const std::string& text) {
    Json::Value v;
    if (text.size()>1024*1024) return {};
    std::unique_ptr<Json::CharReader> reader(Json::CharReaderBuilder().newCharReader());
    if (!reader->parse(text.data(),text.data()+text.size(),&v,nullptr) || !v.isObject()) return {};
    return v;
}
using Socket = WebSocketConnectionPtr;
std::mutex linkMutex;
std::weak_ptr<WebSocketConnection> upstream;
struct Pending {
    std::weak_ptr<WebSocketConnection> sender;
    Json::Value id;
};
std::unordered_map<uint64_t,Pending> waiting;
uint64_t serial=0;
void unavailable(const Pending& pending) {
    if (auto socket=pending.sender.lock(); socket && socket->connected()) {
        Json::Value reply;
        reply["type"]="gameReply";
        reply["requestId"]=pending.id;
        reply["error"]="server_busy";
        socket->send(encode(reply));
    }
}
Pending take(uint64_t id) {
    std::lock_guard<std::mutex> guard(linkMutex);
    const auto it=waiting.find(id);
    if (it==waiting.end()) return {};
    const auto pending=it->second;
    waiting.erase(it);
    return pending;
}

// Public clients never enter this controller. Only the primary owns client
// sockets and issues game grants. A worker owns the entire room state machine.
class EngineLink final : public WebSocketController<EngineLink,false> {
public:
    WS_PATH_LIST_BEGIN
        WS_PATH_ADD("/_bigchat/game-v1");
    WS_PATH_LIST_END
    void handleNewConnection(const HttpRequestPtr& req, const Socket& socket) override {
        if (!allowed(req) || req->path()!=gamePath) return socket->forceClose();
        std::lock_guard<std::mutex> guard(linkMutex);
        if (auto active=upstream.lock(); active && active->connected()) {
            socket->shutdown();
            return;
        }
        upstream=socket;
        socket->send("{\"ready\":true}");
    }
    void handleConnectionClosed(const Socket& socket) override {
        std::lock_guard<std::mutex> guard(linkMutex);
        if (upstream.lock()==socket) upstream.reset();
    }
    void handleNewMessage(const Socket& socket, std::string&& text,
                          const WebSocketMessageType& type) override {
        if (type!=WebSocketMessageType::Text) return;
        {
            std::lock_guard<std::mutex> guard(linkMutex);
            if (upstream.lock()!=socket) return;
        }
        try {
            const auto packet=decode(text);
            if (!packet.isObject() || !packet["actor"].isString() ||
                !packet["body"].isObject() || !packet["seq"].isUInt64()) return;
            const auto actor=packet["actor"].asString();
            if (actor.empty()) return;
            runGame(actor,packet["body"],[&](const Json::Value& result) {
                Json::Value reply;
                reply["seq"]=packet["seq"];
                reply["reply"]=result;
                socket->send(encode(reply));
            });
        } catch (...) { LOG_WARN << "Invalid game command"; }
    }
};

void startLink() {
    static auto client=WebSocketClient::newWebSocketClient(plan.engine.ip,plan.engine.port);
    client->setMessageHandler([](std::string&& text,const WebSocketClientPtr& c,
                                 const WebSocketMessageType& type) {
        if (type!=WebSocketMessageType::Text) return;
        const auto packet=decode(text);
        if (!packet.isObject()) return;
        if (packet["ready"]==true) {
            std::lock_guard<std::mutex> guard(linkMutex);
            upstream=c->getConnection();
            return;
        }
        auto lease=consoleapp::safetyGate.enter();
        if (!lease) return;
        if (packet["seq"].isUInt64() && packet["reply"]["type"]=="gameReply") {
            auto pending=take(packet["seq"].asUInt64());
            if (auto socket=pending.sender.lock(); socket && socket->connected())
                socket->send(encode(packet["reply"]));
        } else if (packet["users"].isArray() && packet["event"].isObject()) {
            const auto& event=packet["event"];
            if (event["type"]!="gameSignal" && event["type"]!="arenaFrame" &&
                event["type"]!="gameUpdate") return;
            std::unordered_set<std::string> recipients;
            for (const auto& u:packet["users"]) if (u.isString()) recipients.insert(u.asString());
            deliver(recipients,event);
        }
    });
    client->setConnectionClosedHandler([](const WebSocketClientPtr&) {
        decltype(waiting) dropped;
        {
            std::lock_guard<std::mutex> guard(linkMutex);
            upstream.reset();
            dropped.swap(waiting);
        }
        for (const auto& entry:dropped) unavailable(entry.second);
    });
    auto request=HttpRequest::newHttpRequest();
    request->setPath(gamePath);
    request->addHeader("X-QX-Link",plan.gameKey);
    // Drogon reconnects the client. Never replay an uncertain move.
    client->connectToServer(request,[](ReqResult status,const HttpResponsePtr&,const WebSocketClientPtr&) {
        if (status!=ReqResult::Ok) LOG_WARN << "Game node unavailable";
    });
}
}

void gameRequest(const Socket& sender,const std::string& user,const Json::Value& body) {
    if (user.empty()) return;
    const bool expects=body["type"]=="gameRoom";
    if (expects && (!body["requestId"].isString() || body["requestId"].asString().size()>100)) return;
    const Pending pending{sender,body["requestId"]};
    Socket socket;
    uint64_t seq=0;
    {
        std::lock_guard<std::mutex> guard(linkMutex);
        socket=upstream.lock();
        if (socket && socket->connected() && (!expects || waiting.size()<2048)) {
            if (expects) waiting.emplace(seq=++serial,pending);
        } else socket.reset();
    }
    if (!socket) {
        if (expects) unavailable(pending);
        return;
    }
    Json::Value packet;
    packet["seq"]=Json::UInt64(seq);
    packet["actor"]=user;
    packet["body"]=body;
    auto payload=encode(packet);
    if (payload.size()>1024*1024) {
        if (expects) unavailable(take(seq));
        return;
    }
    socket->send(payload);
    if (expects) app().getLoop()->runAfter(5.0,[seq] { unavailable(take(seq)); });
}

void gamePush(const std::unordered_set<std::string>& users,const Json::Value& event) {
    Socket socket;
    {
        std::lock_guard<std::mutex> guard(linkMutex);
        socket=upstream.lock();
    }
    if (!socket || !socket->connected()) return;
    Json::Value packet;
    for (const auto& user:users) packet["users"].append(user);
    packet["event"]=event;
    socket->send(encode(packet));
}

HttpResponsePtr failure(int status) {
    Json::Value body;
    body["code"]=status;
    auto response=HttpResponse::newHttpJsonResponse(body);
    response->setStatusCode(static_cast<HttpStatusCode>(status));
    return response;
}
std::shared_ptr<void> mediaAdmission() {
    // Leave capacity for nested ACL / metadata queries on the same pool.
    static std::atomic<int> used{0};
    struct Permit {
        std::shared_ptr<void> transaction;
        ~Permit() { transaction.reset(); --used; }
    };
    auto permit=std::make_shared<Permit>();
    if (++used>6) return {};
    permit->transaction=consoleapp::AdminDao::mediaLease();
    if (!permit->transaction) return {};
    return permit;
}
void verifyPrivate(const Json::Value& check, AdviceCallback reject, AdviceChainCallback proceed) {
    auto req=HttpRequest::newHttpJsonRequest(check);
    req->setPath(privatePath);
    req->setMethod(Post);
    req->addHeader("X-QX-Link",plan.mediaKey);
    auto client=HttpClient::newHttpClient(plan.primary.ip,plan.primary.port);
    client->sendRequest(req,[client,reject,proceed](ReqResult result,const HttpResponsePtr& resp) {
        if (result!=ReqResult::Ok || !resp) return reject(failure(503));
        if (resp->statusCode()!=k204NoContent) return reject(failure(403));
        proceed();
    },2.0);
}
void installLinks() {
    if (!plan.splitMedia() && !plan.splitGame()) return;
    app().registerSyncAdvice([](const HttpRequestPtr& req)->HttpResponsePtr {
        if (!allowed(req)) return failure(404);
        return nullptr;
    });
    if (!plan.core && plan.game) app().registerController(std::make_shared<EngineLink>());
    if (plan.core && !plan.game) app().registerBeginningAdvice(startLink);
    if (plan.core && !plan.media) {
        app().registerHandler(privatePath,[](const HttpRequestPtr& req, AdviceCallback&& cb) {
            auto lease=consoleapp::safetyGate.enter();
            if (!lease || !allowed(req) || req->body().size()>4096) return cb(failure(403));
            try {
                const auto body=req->getJsonObject();
                if (body && body->isObject() && (*body)["kind"].isInt() &&
                    checkPrivate((*body)["actor"].asString(),(*body)["owner"].asString(),
                                                 (*body)["name"].asString(),(*body)["kind"].asInt())) {
                    auto response=HttpResponse::newHttpResponse();
                    response->setStatusCode(k204NoContent);
                    return cb(response);
                }
            } catch (...) { LOG_WARN << "Private media authorization unavailable"; }
            cb(failure(403));
        },{Post});
    }
}
}
