#include "NodePlan.h"
#include "NodeLinks.h"
#include "MediaStorage.h"
#include "ChatManageController.h"
#include "SingleNode.h"
#include "AdminService.h"
#include <chrono>
#include "GroupMemberDao.h"
#include "SafetyMode.h"
#include <shared_mutex>
#include "FriendRelationDao.h"
#include "GameRoomService.h"
#include "GamePresence.h"
#include "UserSpaceDao.h"
#include <iostream>
#include "GameUdpService.h"
#include "Arena.h"
#include <drogon/utils/Utilities.h>
#include "HeartbeatManager.h"
#include "JPushService.h"
#include "GroupChatDao.h"
#include "GroupMemberDao.h"
#include "UserInfoDao.h"
#include "SparkService.h"
#include <algorithm>
#include <chrono>
#include <array>
#include <filesystem>
#include <unordered_set>

// 真正的定义（只出现一次）
std::unordered_map<std::string, WebSocketConnectionPtr> onlineUsers;
std::mutex connMutex;


namespace
{
// Only authenticated chat sessions can issue short-lived, single-use grants.
// The room channel carries reliable commands and results. The stream channel
// connects the embedded engine directly and never receives chat or account credentials.
enum Lane { Chat, Room, Stream, Pending };
struct Identity {
    Lane lane = Chat;
    std::string user;
    std::string canonical;
    std::shared_ptr<single_node::PeerBudget> budget = std::make_shared<single_node::PeerBudget>();
};

WebSocketConnectionPtr onlineTarget(const std::string& user)
{
    std::lock_guard<std::mutex> lock(connMutex);
    auto it = onlineUsers.find(user);
    return it == onlineUsers.end() ? nullptr : it->second;
}

void deliver(const WebSocketConnectionPtr& conn, const std::string& payload)
{
    if (!conn || !conn->connected()) return;
    auto id = conn->getContext<Identity>();
    if (id && id->lane == Chat && !id->budget->offer(payload.size())) {
        ++single_node::stats.slowClients;
        conn->forceClose();
        return;
    }
    conn->send(payload);
}

struct GameLink {
    bool udp = false;
    std::string grant;
    std::chrono::steady_clock::time_point expiry;
    std::weak_ptr<drogon::WebSocketConnection> socket;
};
// Access only under connMutex. Removing the chat session invalidates both links.
std::unordered_map<std::string, std::array<GameLink, 2>> gameLinks;

GamePresence gamePresence;
std::shared_mutex handshakeGate;

void revokeLinks(const std::string& user) {
    auto it = gameLinks.find(user);
    if (it == gameLinks.end()) return;
    if (it->second[1].udp) gameudp::revoke(user);
    for (const auto& link : it->second) {
        if (auto socket = link.socket.lock()) {
            app().getLoop()->queueInLoop([socket] { socket->shutdown(); });
        }
    }
    gameLinks.erase(it);
}

void issueGrant(const WebSocketConnectionPtr& conn, const Json::Value& q) {
    const auto identity = conn->getContext<Identity>();
    if (!identity || identity->lane != Chat || !q["id"].isInt() ||
        !(q["lane"] == "room" || q["lane"] == "stream")) return;
    const auto grant = drogon::utils::secureRandomString(40);
    {
        std::lock_guard<std::mutex> guard(connMutex);
        auto it = onlineUsers.find(identity->user);
        if (it == onlineUsers.end() || it->second != conn) return;
        auto& link = gameLinks[identity->user][q["lane"] == "stream" ? 1 : 0];
        link.grant = grant;
        link.expiry = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    }
    Json::Value reply;
    reply["type"] = "gameGrant";
    reply["id"] = q["id"];
    reply["grant"] = grant;
    conn->send(reply.toStyledString());
}

bool bindGame(const WebSocketConnectionPtr& conn, const Json::Value& q) {
    if (q["type"] != "gameBind" || !q["user"].isString() || !q["grant"].isString() ||
        !(q["lane"] == "room" || q["lane"] == "stream")) return false;
    const auto user = q["user"].asString();
    const Lane lane = q["lane"] == "stream" ? Stream : Room;
    WebSocketConnectionPtr previous;
    const std::string room = q["roomId"].isString() ? q["roomId"].asString() : "";
    const bool wantsUdp = cluster::plan.game && lane == Stream && q["udpVersion"] == 1 &&
        !room.empty() && room.size() <= 128 && canUseGameRelay(user,room);
    Json::Value bound;
    bound["type"] = "gameBound";
    bound["peerVersion"] = 1;
    {
        std::lock_guard<std::mutex> guard(connMutex);
        auto it = gameLinks.find(user);
        if (it == gameLinks.end()) return false;
        auto& link = it->second[lane - 1];
        if (link.grant.empty() || link.grant != q["grant"].asString() ||
            std::chrono::steady_clock::now() >= link.expiry) return false;
        previous = link.socket.lock();
        if (link.udp) gameudp::revoke(user);
        const int port = wantsUdp ? gameudp::open(user,room,link.grant) : 0;
        link.udp = port != 0;
        if (link.udp) {
            bound["udpPort"] = port;
            bound["udpInputs"] = 3;
        }
        link.grant.clear();
        conn->setContext(std::make_shared<Identity>(Identity{lane, user}));
        conn->send(bound.toStyledString());
        link.socket = conn;
    }
    if (previous) previous->shutdown();
    return true;
}

std::string jsonString(const Json::Value& value);
int jsonInt(const Json::Value& value);

JwtTokenUtil& chatTokenUtil()
{
    static JwtTokenUtil instance(
        "c9bb708f526d420ea88d83cd316d662921646869efaf425eb150ab99d20f48bc");
    return instance;
}

std::string notificationBody(const Json::Value& message)
{
    // 隐私消息的正文只能存在于在线会话内存中，任何系统推送或摘要都不得泄露。
    if (message.get("privacyMode", false).asBool()) return "[隐私信息]";
    const int type = jsonInt(message["msgType"]);
    if (type == 1)
    {
        const auto text = message["msgContent"].asString();
        if (text.rfind(u8"[游戏邀请] ", 0) == 0)
        {
            const auto link = text.find("bigchat://game/");
            if (link != std::string::npos)
                return text.substr(0, (std::min)(text.find_first_of("\r\n"), link));
        }
        return text;
    }
    if (type == 2) return "[图片]";
    if (type == 3) return "[语音]";
    if (type == 4) return "[视频]";
    if (type == 5) return "[文件]";
    return "你收到了一条新消息";
}

std::string displayNameForUser(const std::string& userId)
{
    const auto user = UserInfoDao().getUserinfo(userId);
    return user.getNickName().empty() ? userId : user.getNickName();
}

std::string displayNameInGroup(uint64_t groupId, const std::string& userId)
{
    const auto members = GroupMemberDao().getMembersByGroup(groupId);
    const auto it = std::find_if(members.begin(), members.end(),
        [&userId](const GroupMemberModel& member) {
            return member.getUserId() == userId;
        });
    if (it != members.end() && !it->getGroupNickName().empty())
        return it->getGroupNickName();
    return displayNameForUser(userId);
}

std::string truncateUtf8(const std::string& value, std::size_t maxCharacters)
{
    std::size_t offset = 0;
    std::size_t characters = 0;
    while (offset < value.size() && characters < maxCharacters)
    {
        const auto lead = static_cast<unsigned char>(value[offset]);
        const std::size_t width = lead < 0x80 ? 1 :
            (lead & 0xE0) == 0xC0 ? 2 :
            (lead & 0xF0) == 0xE0 ? 3 :
            (lead & 0xF8) == 0xF0 ? 4 : 1;
        offset = (std::min)(value.size(), offset + width);
        ++characters;
    }
    return offset < value.size() ? value.substr(0, offset) + u8"…" : value;
}

struct PrivacyMessageState
{
    std::string messageKey;
    Json::Value messageId;
    std::string senderId;
    std::unordered_set<std::string> recipients;
    std::unordered_set<std::string> readers;
    bool isGroup{false};
    int readDelaySeconds{10};
    std::string mediaOwnerId;
    std::string mediaName;
    int messageType{1};
    uint64_t groupId{0};
    std::chrono::steady_clock::time_point expires;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> readUntil;
};

std::unordered_map<std::string, PrivacyMessageState> privacyMessages;
std::mutex privacyMessagesMutex;

// 将客户端传入的秒数限制在允许范围内；无效或非正数输入使用默认值。
int clampSeconds(const Json::Value& value, int fallback, int minimum, int maximum)
{
    const int parsed = jsonInt(value);
    // 用括号阻止 Windows 头文件中的 min/max 宏展开标准库函数名。
    return (std::max)(minimum,
        (std::min)(maximum, parsed > 0 ? parsed : fallback));
}

std::string messageKey(const Json::Value& value)
{
    if (value.isString()) return value.asString();
    if (value.isUInt64()) return std::to_string(value.asUInt64());
    if (value.isInt64()) return std::to_string(value.asInt64());
    if (value.isUInt()) return std::to_string(value.asUInt());
    if (value.isInt()) return std::to_string(value.asInt());
    return {};
}

bool isOnline(const std::string& userId)
{
    std::lock_guard<std::mutex> lock(connMutex);
    const auto it = onlineUsers.find(userId);
    return it != onlineUsers.end() && it->second && it->second->connected();
}

void sendToUsers(const std::unordered_set<std::string>& userIds,
                 const Json::Value& event)
{
    std::vector<WebSocketConnectionPtr> recipients;
    if (!cluster::plan.core) {
        cluster::gamePush(userIds,event);
        return;
    }
    const bool frame = event["type"] == "arenaFrame";
    std::string payload;
    if (frame) {
        Json::StreamWriterBuilder writer;
        writer["indentation"] = "";
        payload = Json::writeString(writer,event);
    } else {
        payload = jsonString(event);
    }
    {
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& userId : userIds)
        {
            const auto it = onlineUsers.find(userId);
            if (it != onlineUsers.end() && it->second && it->second->connected())
            {
                auto target = it->second;
                const bool signal = event["type"] == "gameSignal";
                auto game = gameLinks.find(userId);
                if (game != gameLinks.end() &&
                    (signal || event["type"] == "arenaFrame" || event["type"] == "gameUpdate")) {
                    const auto& link = game->second[event["type"] == "gameUpdate" ? 0 : 1];
                    if (auto socket = link.socket.lock(); socket && socket->connected()) {
                        if (frame && link.udp && gameudp::frame(userId,event["roomId"].asString(),payload))
                            continue;
                        target = socket;
                    }
                }
                // Never expose SDP or ICE addresses to chat listeners.
                if (!signal || target != it->second) recipients.push_back(target);
            }
        }
    }
    for (const auto& recipient : recipients) recipient->send(payload);
}

// The notification carries no game ID. Reading it requires a fresh friend
// check on the viewer's connection, never on the player's heartbeat path.
void refreshProfiles(const GamePresence::Viewers& viewers, const std::string& user)
{
    if (viewers.empty()) return;
    Json::Value event;
    event["type"] = "profileGameChanged";
    event["userName"] = user;
    sendToUsers(viewers, event);
}

void scheduleArena(const std::string& id,
                   std::chrono::steady_clock::time_point due = {})
{
    using Clock = std::chrono::steady_clock;
    const double delay = due == Clock::time_point{} ? 1.0 / arena::rate :
        std::chrono::duration<double>(due - Clock::now()).count();
    app().getLoop()->runAfter((std::max)(0.001, delay), [id]() {
        const auto frame = advanceArena(id);
        if (frame.arenaActive) scheduleArena(id,frame.nextArenaTick);
        if (!frame.recipients.empty()) sendToUsers(frame.recipients, frame.update);
    });
}

void scheduleArenaPick(const std::string& id, std::chrono::steady_clock::time_point deadline)
{
    using Clock = std::chrono::steady_clock;
    const auto delay = std::chrono::duration<double>(deadline - Clock::now()).count();
    app().getLoop()->runAfter((std::max)(0.001, delay), [id, deadline]() {
        const auto result = finishArenaPick(id, deadline, Clock::now());
        if (result.pickDeadline != Clock::time_point{}) scheduleArenaPick(id, deadline);
        if (!result.startArena.empty()) scheduleArena(result.startArena);
        if (!result.recipients.empty()) sendToUsers(result.recipients, result.update);
    });
}

void sendPrivacyDestroy(const PrivacyMessageState& state,
                        const std::unordered_set<std::string>& userIds,
                        const std::string& reason)
{
    Json::Value event;
    event["type"] = "privacyMessageDestroy";
    event["msgId"] = state.messageId;
    event["privacyMode"] = true;
    event["reason"] = reason;
    sendToUsers(userIds, event);
}

bool safePathSegment(const std::string& value)
{
    return !value.empty() && value != "." && value != ".." &&
        value.find('/') == std::string::npos &&
        value.find('\\') == std::string::npos &&
        value.find(':') == std::string::npos;
}

void removePrivacyMedia(const PrivacyMessageState& state)
{
    if (!safePathSegment(state.mediaOwnerId) ||
        !safePathSegment(state.mediaName)) return;
    std::filesystem::path root;
    switch (state.messageType)
    {
    case 2: root = "./imageData"; break;
    case 3: root = "./audioData"; break;
    case 4: root = "./videoData"; break;
    case 5: root = "./fileData"; break;
    default: return;
    }
    std::error_code ignored;
    std::filesystem::remove(
        media::storage().find(root / state.mediaOwnerId / state.mediaName), ignored);
    if (state.messageType == 4)
    {
        std::filesystem::remove(
            media::storage().find(std::filesystem::path("./imageData") / state.mediaOwnerId /
                (state.mediaName + ".cover.jpg")), ignored);
    }
}

void expireUnreadPrivacyMessage(const std::string& key, std::chrono::steady_clock::time_point deadline)
{
    PrivacyMessageState state;
    {
        std::lock_guard<std::mutex> lock(privacyMessagesMutex);
        const auto it = privacyMessages.find(key);
        if (it == privacyMessages.end() ||
            it->second.expires != deadline || it->second.readers.size() == it->second.recipients.size()) return;
        state = it->second;
        privacyMessages.erase(it);
    }
    auto holders = state.recipients;
    holders.insert(state.senderId);
    sendPrivacyDestroy(state, holders, "unread_timeout");
    removePrivacyMedia(state);
}

bool registerPrivacyMessage(const Json::Value& jsonMsg,
                            const std::string& senderId,
                            const std::unordered_set<std::string>& recipients,
                            bool isGroup)
{
    PrivacyMessageState state;
    state.messageKey = messageKey(jsonMsg["msgId"]);
    state.messageId = jsonMsg["msgId"];
    state.senderId = senderId;
    state.recipients = recipients;
    state.isGroup = isGroup;
    if (isGroup) state.groupId = jsonMsg["receiveId"].asUInt64();
    state.readDelaySeconds = clampSeconds(
        jsonMsg["privacyReadDelaySeconds"], 10, 5, 60);
    state.messageType = jsonInt(jsonMsg["msgType"]);
    state.mediaOwnerId = senderId;
    state.mediaName = jsonMsg["msgContent"].asString();
    if (state.messageType == 3 || state.messageType == 5)
    {
        Json::Value payload;
        Json::CharReaderBuilder builder;
        std::string errors;
        std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
        const auto content = state.mediaName;
        if (reader->parse(content.data(), content.data() + content.size(),
                          &payload, &errors))
        {
            // Only remove uploads belonging to the authenticated sender.
            state.mediaName = payload.get(
                state.messageType == 3 ? "audioName" : "storedName", "").asString();
        }
    }
    const int unreadDelay = clampSeconds(
        jsonMsg["privacyUnreadDelaySeconds"], 180, 60, 300);
    state.expires = std::chrono::steady_clock::now() + std::chrono::seconds(unreadDelay);
    if (state.messageKey.empty()) return false;
    {
        std::lock_guard<std::mutex> lock(privacyMessagesMutex);
        if (!privacyMessages.emplace(state.messageKey, state).second) return false;
    }
    app().getLoop()->runAfter(unreadDelay, [key = state.messageKey, deadline = state.expires]() {
        expireUnreadPrivacyMessage(key, deadline);
    });
    return true;
}

bool markPrivacyMessageRead(const Json::Value& jsonMsg,
                            const std::string& reader)
{
    const std::string key = messageKey(jsonMsg["msgId"]);
    PrivacyMessageState state;
    bool allRead = false;

    {
        std::lock_guard<std::mutex> lock(privacyMessagesMutex);
        const auto it = privacyMessages.find(key);
        if (it == privacyMessages.end() ||
            it->second.recipients.count(reader) == 0) return false;
        if (!it->second.readers.insert(reader).second) return true;
        it->second.readUntil[reader] = std::chrono::steady_clock::now() +
            std::chrono::seconds(it->second.readDelaySeconds);
        state = it->second;
        allRead = state.readers.size() == state.recipients.size();
    }

    Json::Value readEvent;
    readEvent["type"] = "privacyMessageRead";
    readEvent["msgId"] = state.messageId;
    readEvent["reader"] = reader;
    readEvent["privacyMode"] = true;
    readEvent["destroyAfterSeconds"] = state.readDelaySeconds;
    sendToUsers({state.senderId, reader}, readEvent);

    app().getLoop()->runAfter(state.readDelaySeconds,
        [state, reader, allRead]() {
            if (state.isGroup)
            {
                sendPrivacyDestroy(state, {reader}, "read_timeout");
            }
            else
            {
                sendPrivacyDestroy(
                    state, {state.senderId, reader}, "read_timeout");
            }
            if (!state.isGroup || allRead) {
                {
                    std::lock_guard<std::mutex> lock(privacyMessagesMutex);
                    const auto it = privacyMessages.find(state.messageKey);
                    if (it == privacyMessages.end() || it->second.expires != state.expires) return;
                    privacyMessages.erase(it);
                }
                removePrivacyMedia(state);
            }
        });

    if (state.isGroup && allRead)
    {
        // Keep the all-read state visible to the sender for two seconds.
        app().getLoop()->runAfter(2.0, [state]() {
            sendPrivacyDestroy(state, {state.senderId}, "all_read");
        });
    }
    return true;
}

std::string connectedUserName(const WebSocketConnectionPtr& conn)
{
    const auto user = conn->getContext<Identity>();
    if (!user) return {};
    std::lock_guard<std::mutex> lock(connMutex);
    const auto it = onlineUsers.find(user->user);
    if (user->lane != Chat) {
        const auto game = gameLinks.find(user->user);
        if (it == onlineUsers.end() || !it->second->connected() || game == gameLinks.end() ||
            game->second[user->lane - 1].socket.lock() != conn) return {};
        return user->user;
    }
    // A superseded socket can still have pending callbacks.
    return it != onlineUsers.end() && it->second == conn ? user->user : std::string{};
}

std::string jsonString(const Json::Value& value)
{
    Json::StreamWriterBuilder builder;
    return Json::writeString(builder, value);
}

int jsonInt(const Json::Value& value)
{
    if (value.isInt() || value.isUInt() || value.isInt64() || value.isUInt64())
    {
        return value.asInt();
    }
    if (value.isString())
    {
        try
        {
            return std::stoi(value.asString());
        }
        catch (...)
        {
        }
    }
    return 0;
}
}

bool cluster::checkPrivate(const std::string& actor,const std::string& owner,const std::string& name,int kind)
{
    return ChatWSServer::mayReadPrivate(actor,owner,name,kind);
}

void cluster::deliver(const std::unordered_set<std::string>& users,const Json::Value& event)
{
    sendToUsers(users,event);
}

void cluster::runGame(const std::string& user,const Json::Value& body,
                      const std::function<void(const Json::Value&)>& reply)
{
    if (user.empty()) return;
    if (body["type"]=="arenaInput") {
        arenaInput(user,body);
        return;
    }
    if (body["type"]=="gameSignal") {
        const auto result=gameSignal(user,body);
        if (!result.recipients.empty()) sendToUsers(result.recipients,result.update);
        return;
    }
    if (body["type"]!="gameRoom") return;
    const auto result=handleGameRoom(user,body,[] { return drogon::utils::getUuid(); });
    reply(result.reply);
    if (result.pickDeadline != std::chrono::steady_clock::time_point{})
        scheduleArenaPick(result.reply["room"]["roomId"].asString(), result.pickDeadline);
    if (!result.startArena.empty()) scheduleArena(result.startArena);
    if (!result.recipients.empty()) sendToUsers(result.recipients,result.update);
    for (const auto& item:result.personalUpdates)
        sendToUsers({item.first},item.second);
}

bool ChatWSServer::mayReadPrivate(const std::string& actor, const std::string& owner,
                                  const std::string& name, int type)
{
    uint64_t groupId = 0;
    {
        std::lock_guard<std::mutex> lock(privacyMessagesMutex);
        const auto now = std::chrono::steady_clock::now();
        for (const auto& item : privacyMessages) {
            const auto& state = item.second;
            if (owner != state.mediaOwnerId) continue;
            const bool cover = state.messageType == 4 && type == 2 &&
                               name == state.mediaName + ".cover.jpg";
            if (!cover && (state.messageType != type || name != state.mediaName)) continue;
            if (actor != owner && !state.recipients.count(actor)) return false;
            const auto deadline = state.readUntil.find(actor);
            if (now >= (deadline == state.readUntil.end() ? state.expires : deadline->second))
                return false;
            if (!state.isGroup) return true;
            groupId = state.groupId;
            break;
        }
    }
    return groupId && GroupMemberDao().isUserInGroup(groupId, actor);
}


std::vector<std::string> ChatWSServer::onlineAccounts()
{
    std::unordered_set<std::string> names;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& item : onlineUsers) {
            if (!item.second || !item.second->connected()) continue;
            const auto id = item.second->getContext<Identity>();
            if (id) names.insert(id->canonical);
        }
    }
    std::vector<std::string> result(names.begin(), names.end());
    std::sort(result.begin(), result.end());
    return result;
}

std::unique_lock<std::shared_mutex> ChatWSServer::tryLockOffline(const std::string& account)
{
    // The caller holds a login row lock. Never wait for a handshake that may need it.
    std::unique_lock<std::shared_mutex> gate(handshakeGate, std::try_to_lock);
    if (!gate) throw 503;
    std::lock_guard<std::mutex> lock(connMutex);
    for (const auto& item : onlineUsers) {
        if (!item.second || !item.second->connected()) continue;
        const auto id = item.second->getContext<Identity>();
        if (id && id->canonical == account) return {};
    }
    return gate;
}

void ChatWSServer::disconnectForSafety()
{
    std::unordered_map<std::string, WebSocketConnectionPtr> sockets;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        sockets.swap(onlineUsers);
        for (const auto &entry : sockets) {
            HeartbeatManager::GetInstance().disconnected(entry.first);
            revokeLinks(entry.first);
            gamePresence.disconnect(entry.first);
        }
    }
    Json::Value event;
    event["type"] = "sessionInvalidated";
    event["message"] = u8"安全模式已开启，请等待管理员解除后重新登录";
    event["safety"] = consoleapp::safetyStatus();
    const auto payload = jsonString(event);
    for (const auto &entry : sockets) {
        if (entry.second && entry.second->connected()) {
            entry.second->send(payload);
            entry.second->shutdown();
        }
    }
    std::unordered_map<std::string, PrivacyMessageState> ephemeral;
    {
        std::lock_guard<std::mutex> lock(privacyMessagesMutex);
        ephemeral.swap(privacyMessages);
    }
    for (const auto &item : ephemeral) removePrivacyMedia(item.second);
}

void ChatWSServer::revokeAccount(const std::string& account)
{
    // Wait for handshakes which passed DB validation before the version bump.
    // The transaction has already released its connection at this point.
    std::vector<std::string> aliases;
    {
        std::unique_lock<std::shared_mutex> gate(handshakeGate);
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& item : onlineUsers) {
            if (!item.second) continue;
            const auto id = item.second->getContext<Identity>();
            if (id && id->canonical == account) aliases.push_back(item.first);
        }
    }
    for (const auto& alias : aliases) closeConnectionByUser(alias, true);
}

void ChatWSServer::closeConnectionByUser(const std::string& userName, bool invalidate, bool onlyExpired)
{
    WebSocketConnectionPtr connection;
    GamePresence::Viewers viewers;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        auto& heartbeat = HeartbeatManager::GetInstance();
        if (onlyExpired && heartbeat.oldestExpired() != userName) return;
        heartbeat.disconnected(userName);
        if (onlyExpired) ++single_node::stats.expired;
        auto it = onlineUsers.find(userName);
        if (it != onlineUsers.end())
        {
            connection = it->second;
            viewers = gamePresence.disconnect(userName);
            revokeLinks(userName);
            onlineUsers.erase(it);
        }
    }
    if (!connection) return;
    if (invalidate && connection->connected()) {
        Json::Value event;
        event["type"]="sessionInvalidated";
        connection->send(jsonString(event));
    }
    refreshProfiles(viewers, userName);
    if (connection->connected()) connection->shutdown();
}

void ChatWSServer::notifyGroupHistoryDeleted(
    const std::vector<std::string>& memberIds,
    uint64_t groupId,
    const std::string& operatorId)
{
    Json::Value event;
    event["type"] = "groupChatHistoryDeleted";
    event["groupId"] = Json::UInt64(groupId);
    event["operatorId"] = operatorId;
    event["deletedAt"] = Json::UInt64(Logger::GetInstance().getcurrentTime());
    event["message"] = "群主或管理员已删除当前群聊的全部聊天记录";
    const std::string payload = jsonString(event);

    std::vector<WebSocketConnectionPtr> recipients;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& memberId : memberIds)
        {
            // 发起删除的群主由 HTTP 页面流程负责清理和退出，避免重复处理。
            if (memberId == operatorId) continue;
            const auto it = onlineUsers.find(memberId);
            if (it != onlineUsers.end() && it->second && it->second->connected())
            {
                recipients.push_back(it->second);
            }
        }
    }
    for (const auto& recipient : recipients)
    {
        recipient->send(payload);
    }
}

void ChatWSServer::notifyGroupMembersRemoved(
    const std::vector<std::string>& removedUserIds,
    uint64_t groupId,
    const std::string& operatorId)
{
    Json::Value event;
    event["type"] = "groupMemberRemoved";
    event["groupId"] = Json::UInt64(groupId);
    event["operatorId"] = operatorId;
    event["removedAt"] = Json::UInt64(Logger::GetInstance().getcurrentTime());
    event["message"] = "您已被移出该群聊";
    const std::string payload = jsonString(event);

    std::vector<WebSocketConnectionPtr> recipients;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& userId : removedUserIds)
        {
            if (userId == operatorId) continue;
            const auto it = onlineUsers.find(userId);
            if (it != onlineUsers.end() && it->second && it->second->connected())
            {
                recipients.push_back(it->second);
            }
        }
    }
    for (const auto& recipient : recipients) recipient->send(payload);
}

void ChatWSServer::notifyGroupMemberRoleUpdated(
    const std::vector<std::string>& memberIds,
    uint64_t groupId,
    const std::string& targetUserId,
    uint8_t role,
    const std::string& operatorId)
{
    Json::Value event;
    event["type"] = "groupMemberRoleUpdated";
    event["groupId"] = Json::UInt64(groupId);
    event["userName"] = targetUserId;
    event["role"] = role;
    event["operatorId"] = operatorId;
    const std::string payload = jsonString(event);

    std::vector<WebSocketConnectionPtr> recipients;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& memberId : memberIds)
        {
            const auto it = onlineUsers.find(memberId);
            if (it != onlineUsers.end() && it->second && it->second->connected())
            {
                recipients.push_back(it->second);
            }
        }
    }
    for (const auto& recipient : recipients) recipient->send(payload);
}

void ChatWSServer::notifyGroupMemberMuteUpdated(
    const std::vector<std::string>& memberIds,
    uint64_t groupId,
    const std::string& targetUserId,
    bool muted,
    const std::string& operatorId)
{
    Json::Value event;
    event["type"] = "groupMemberMuteUpdated";
    event["groupId"] = Json::UInt64(groupId);
    event["userName"] = targetUserId;
    event["muted"] = muted;
    event["operatorId"] = operatorId;
    const std::string payload = jsonString(event);

    std::vector<WebSocketConnectionPtr> recipients;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        for (const auto& memberId : memberIds)
        {
            const auto it = onlineUsers.find(memberId);
            if (it != onlineUsers.end() && it->second && it->second->connected())
                recipients.push_back(it->second);
        }
    }
    for (const auto& recipient : recipients) recipient->send(payload);
}

void ChatWSServer::notifyGroupSystemMessages(
    const std::vector<std::string>& memberIds,
    const Json::Value& messages)
{
    if (!messages.isArray() || messages.empty()) return;
    for (const auto& message : messages)
    {
        const std::string payload = jsonString(message);
        std::vector<WebSocketConnectionPtr> recipients;
        {
            std::lock_guard<std::mutex> lock(connMutex);
            for (const auto& memberId : memberIds)
            {
                const auto it = onlineUsers.find(memberId);
                if (it != onlineUsers.end() && it->second && it->second->connected())
                {
                    recipients.push_back(it->second);
                }
            }
        }
        for (const auto& recipient : recipients) recipient->send(payload);
    }
}

void ChatWSServer::notifySystemNotices(const std::vector<std::string>& accounts) noexcept
{
    if (accounts.empty()) return;
    try {
        Json::Value hint;
        hint["type"] = "systemNoticeChanged";
        sendToUsers(std::unordered_set<std::string>(accounts.begin(), accounts.end()), hint);
    } catch (...) {
        LOG_WARN << "Notice saved; realtime hint unavailable";
    }
}

void ChatWSServer::notifySparkEvent(const std::string& userId, const Json::Value& event) noexcept
{
    if (userId.empty()) return;
    try {
        sendToUsers({userId}, event);
    } catch (...) {}
}

void ChatWSServer::publishPoints(const std::vector<std::string>& users, Json::Value message)
{
    const bool group = message["receiveType"].asInt()==2;
    const auto sender = message["sendUserId"].asString();
    const auto name = displayNameForUser(sender);
    Json::Value extras;
    extras["eventType"]=group?"groupMessage":"privateMessage";
    extras["senderName"]=message["senderName"]=name;
    extras["senderId"]=sender;
    extras["sessionId"]=message["sessionId"];
    extras["msgId"]=message["msgId"];
    if (group) {
        const int id=message["receiveId"].asInt();
        extras["groupId"]=id;
        extras["groupName"]=message["groupName"]=GroupChatDao().getGroupById(id).getGroupName();
    }
    sendToUsers(std::unordered_set<std::string>(users.begin(),users.end()),message);
    const std::string preview=group?u8"[星贝福袋]":u8"[星贝赠礼]";
    extras["preview"]=preview;
    JPushService::pushToUsers(users,group?extras["groupName"].asString():name,preview,extras);
}

void ChatWSServer::notifyFriendRequestUpdated(
    const std::vector<std::string>& userIds,
    const Json::Value& request,
    const std::string& action)
{
    Json::Value event = request;
    event["type"] = "friendRequestUpdated";
    event["action"] = action;
    event["serverTime"] = Json::UInt64(Logger::GetInstance().getcurrentTime());
    std::unordered_set<std::string> uniqueUsers(
        userIds.begin(), userIds.end());
    sendToUsers(uniqueUsers, event);
    if (action == "created")
    {
        Json::Value extras;
        extras["eventType"] = "friendRequest";
        extras["fromUserId"] = request["fromUserId"];
        JPushService::pushToUsers(
            {request["toUserId"].asString()}, "新的朋友",
            request.get("applyMsg", "收到一条好友申请").asString(), extras);
    }
    else if (action == "accepted" || action == "rejected")
    {
        Json::Value extras;
        extras["eventType"] = "friendRequestUpdated";
        extras["action"] = action;
        extras["fromUserId"] = request["fromUserId"];
        JPushService::pushToUsers(
            {request["fromUserId"].asString()}, "好友申请",
            action == "accepted" ? "对方已同意你的好友申请"
                                 : "对方已拒绝你的好友申请",
            extras);
    }
}

void ChatWSServer::notifyAutomaticFriendGreeting(
    const std::string& recipientId,
    const Json::Value& greeting)
{
    if (recipientId.empty() || !greeting.isObject()) return;
    Json::Value event = greeting;
    event["type"] = "message";
    sendToUsers({recipientId}, event);
}

void ChatWSServer::notifyMomentInteraction(
    const std::string& recipientId,
    const Json::Value& notification)
{
    if (recipientId.empty() || !notification.isObject()) return;
    Json::Value event = notification;
    event["type"] = "momentInteraction";
    sendToUsers({recipientId}, event);
}

void ChatWSServer::handleNewConnection(const HttpRequestPtr& req,
    const WebSocketConnectionPtr& conn)
{
    if (!cluster::plan.core) return conn->forceClose();
    auto lease = consoleapp::safetyGate.enter();
    if (!lease) {
        Json::Value event;
        event["type"] = "sessionInvalidated";
        event["safety"] = consoleapp::safetyStatus();
        conn->send(jsonString(event));
        conn->shutdown();
        return;
    }
    if (req->path() == "/api/game") {
        conn->setContext(std::make_shared<Identity>(Identity{Pending, {}}));
        // Until bound, accept only one handshake, never a chat command.
        std::weak_ptr<drogon::WebSocketConnection> pending = conn;
        app().getLoop()->runAfter(12, [pending] {
            std::lock_guard<std::mutex> guard(connMutex);
            if (auto socket = pending.lock()) {
                const auto id = socket->getContext<Identity>();
                if (!id || id->lane == Pending) socket->shutdown();
            }
        });
        return;
    }
    const std::string userName = req->getParameter("userName");
    std::shared_lock<std::shared_mutex> handshake(handshakeGate);
    std::string canonical;
    const auto token = chatTokenUtil().extractBearerToken(req);
    const auto payload = token.has_value()
        ? chatTokenUtil().parsePayload(*token, &canonical)
        : std::unordered_map<std::string, std::string>{};
    const auto userIt = payload.find("userId");
    if (userName.empty() || userIt == payload.end() || userIt->second != userName)
    {
        Json::Value event;
        event["type"] = "sessionInvalidated";
        event["safety"] = consoleapp::safetyStatus();
        event["message"] = u8"登录状态已失效，请重新登录";
        conn->send(jsonString(event));
        conn->shutdown();
        return;
    }

    conn->setContext(std::make_shared<Identity>(Identity{Chat, userName, canonical}));
    WebSocketConnectionPtr previousConnection;
    GamePresence::Viewers viewers;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        const auto existing = onlineUsers.find(userName);
        if (existing != onlineUsers.end() && existing->second != conn)
        {
            previousConnection = existing->second;
        }
        viewers = gamePresence.disconnect(userName);
        revokeLinks(userName);
        onlineUsers[userName] = conn;
        HeartbeatManager::GetInstance().connected(userName);
    }
    handshake.unlock();
    refreshProfiles(viewers, userName);

    if (previousConnection && previousConnection->connected())
    {
        Json::Value event;
        event["type"] = "sessionReplaced";
        event["message"] = u8"你的账号已在其他设备登录";
        event["replacedAt"] = Json::UInt64(
            Logger::GetInstance().getcurrentTime());
        previousConnection->send(jsonString(event));
        previousConnection->shutdown();
    }
}

void ChatWSServer::handleNewMessage(const WebSocketConnectionPtr& conn,
    std::string&& message,
    const WebSocketMessageType& type)
{
    auto lease = consoleapp::safetyGate.enter();
    if (!lease) return;
    if (type != WebSocketMessageType::Text)
    {
        return;
    }

    Json::Value jsonMsg;
    Json::CharReaderBuilder builder;
    std::string errs;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    if (!reader->parse(message.data(), message.data() + message.size(), &jsonMsg, &errs))
    {
        return;
    }

    if (!jsonMsg.isObject() || !jsonMsg["type"].isString()) return;
    const auto identity = conn->getContext<Identity>();
    if (!identity || identity->lane == Pending) {
        if (!identity || !bindGame(conn, jsonMsg)) conn->shutdown();
        return;
    }
    const std::string msgType = jsonMsg["type"].asString();
    if ((msgType == "chat" || msgType == "groupChat" || msgType == "gameRoom") &&
        !connectedUserName(conn).empty()) consoleapp::activity(identity->user);
    if ((msgType == "chat" || msgType == "groupChat") && jsonMsg["msgContent"].isString()) {
        const auto text=jsonMsg["msgContent"].asString();
        if (text.rfind(u8"[星贝赠礼] #",0)==0 || text.rfind(u8"[星贝福袋] #",0)==0 ||
            text.rfind(u8"[积分赠礼] #",0)==0 || text.rfind(u8"[积分福袋] #",0)==0) {
            jsonMsg["msgContent"]=" "+text;
        }
    }
    if (msgType == "gameGrant") {
        issueGrant(conn, jsonMsg);
        return;
    }
    if (msgType == "gameSignal" &&
        (identity->lane != Stream || message.size() > 16384)) return;
    if (identity->lane != Chat) {
        if (msgType == "gamePing" && jsonMsg["id"].isInt() && !connectedUserName(conn).empty()) {
            Json::Value pong;
            pong["type"] = "gamePong";
            pong["id"] = jsonMsg["id"];
            conn->send(jsonString(pong));
            return;
        }
        if (msgType != "gameSignal" && msgType != (identity->lane == Room ? "gameRoom" : "arenaInput")) return;
    }

    if (msgType == "arenaInput" || msgType == "gameRoom" || msgType == "gameSignal")
    {
        const auto actor = connectedUserName(conn);
        if (cluster::plan.game)
            cluster::runGame(actor,jsonMsg,[&](const Json::Value& reply) { conn->send(jsonString(reply)); });
        else
            cluster::gameRequest(conn,actor,jsonMsg);
        return;
    }

    // 心跳处理
    if (msgType == "ping")
    {
        const auto& authenticatedUser = identity->user;
        if (!jsonMsg["userName"].isString() ||
            authenticatedUser != jsonMsg["userName"].asString()) return;
        const auto game = jsonMsg["playingGame"].isString()
            ? jsonMsg["playingGame"].asString() : std::string{};
        GamePresence::Viewers viewers;
        bool started = false;
        {
            std::lock_guard<std::mutex> lock(connMutex);
            const auto it = onlineUsers.find(authenticatedUser);
            if (it == onlineUsers.end() || it->second != conn) return;
            HeartbeatManager::GetInstance().renew(authenticatedUser);
            identity->budget->renew();
            ++single_node::stats.pings;
            viewers = gamePresence.heartbeat(authenticatedUser, game, GamePresence::Clock::now(), &started);
        }
        // Persist the first visible play even if the later exit POST never arrives.
        // Keep database work off the socket loop and outside connMutex.
        if (started)
        {
            const auto when = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto key = std::hash<std::string>{}(authenticatedUser);
            if (!single_node::chat().post(key, message.size(), [lease, user = authenticatedUser, game, when] {
                try { UserSpaceDao().recordGame(user, game, when); }
                catch (const std::exception& error) {
                    std::cerr << "Record game start failed: " << error.what() << '\n';
                }
            })) ++single_node::stats.busy;
        }
        refreshProfiles(viewers, authenticatedUser);
        return;
    }
    // Serialize ordinary messages by conversation, including both directions.
    // Keep the safety gate lease until the worker finishes.
    size_t key = std::hash<std::string>{}(identity->user);
    if (msgType == "groupChat" && jsonMsg["receiveId"].isInt())
        key = std::hash<int>{}(jsonMsg["receiveId"].asInt());
    else if ((msgType == "groupChatRead" || msgType == "groupChatCallback") &&
             jsonMsg.isMember("groupId") && jsonMsg["groupId"].isInt())
        key = std::hash<int>{}(jsonMsg["groupId"].asInt());
    else if ((msgType == "chat" || msgType == "chatCallback") && jsonMsg["receiveId"].isString())
        key ^= std::hash<std::string>{}(jsonMsg["receiveId"].asString());

    auto body = std::make_shared<Json::Value>(std::move(jsonMsg));
    auto budget = identity->budget;
    if (budget->queued.fetch_add(1) < 64 &&
        single_node::chat().post(key, message.size(), [conn, budget, lease, body, msgType] {
            struct Release {
                single_node::PeerBudget& peer;
                ~Release() { --peer.queued; }
            } release{*budget};
            try {
                if (conn->connected() && !connectedUserName(conn).empty())
                    processMessage(conn, *body, msgType);
            } catch (...) {
                conn->forceClose();
                throw;
            }
        })) return;

    --budget->queued;
    ++single_node::stats.busy;
    if (msgType == "chat") {
        conn->send(ChatService().messageFailed(*body, "server_busy"));
    } else if (msgType == "groupChat") {
        Json::Value failure = *body;
        failure["type"] = "groupChatCallback";
        failure["code"] = 101;
        failure["clientMsgId"] = (*body)["msgId"];
        failure["error"] = "server_busy";
        conn->send(jsonString(failure));
    } else {
        conn->forceClose();
    }
}

void ChatWSServer::processMessage(const WebSocketConnectionPtr& conn,
                                  Json::Value& jsonMsg, const std::string& msgType)
{
    if (msgType == "videoCallInvite" || msgType == "videoCallAccept" ||
        msgType == "videoCallReject" || msgType == "videoCallHangup") {
        const auto actor = connectedUserName(conn);
        if (actor.empty() || !jsonMsg["sender"].isString() ||
            jsonMsg["sender"].asString() != actor || !jsonMsg["receiver"].isString() ||
            !FriendRelationDao().hasAcceptedRelation(actor, jsonMsg["receiver"].asString())) return;
    }
    if (msgType == "watchProfileGame")
    {
        const auto viewer = connectedUserName(conn);
        if (viewer.empty() || !jsonMsg["target"].isString()) return;
        const auto target = jsonMsg["target"].asString();
        if (target.size() > 50) return;
        const bool allowed = !target.empty() &&
            (viewer == target || FriendRelationDao().hasAcceptedRelation(viewer, target));
        Json::Value reply;
        reply["type"] = "profileGame";
        reply["userName"] = target;
        {
            std::lock_guard<std::mutex> lock(connMutex);
            const auto it = onlineUsers.find(viewer);
            if (it == onlineUsers.end() || it->second != conn) return;
            reply["gameId"] = gamePresence.watch(viewer, target, allowed);
        }
        if (!target.empty()) conn->send(jsonString(reply));
        return;
    }

    // 正常聊天
    if (msgType == "chat")
    {
        ChatService chatService;
        const std::string authenticatedUser = connectedUserName(conn);
        if (authenticatedUser.empty() ||
            authenticatedUser != jsonMsg["sendUserId"].asString())
        {
            conn->send(chatService.messageFailed(jsonMsg, "invalid sender"));
            return;
        }
        if (jsonMsg.get("privacyMode", false).asBool())
        {
            const std::string receiveId = jsonMsg["receiveId"].asString();
            if (!FriendRelationDao().hasAcceptedRelation(
                    authenticatedUser, receiveId))
            {
                conn->send(chatService.messageFailed(jsonMsg, "not_friends"));
                return;
            }
            if (receiveId.empty() || !isOnline(receiveId))
            {
                conn->send(chatService.messageFailed(
                    jsonMsg, "privacy recipient is offline"));
                return;
            }
            jsonMsg["sendTime"] = Json::UInt64(
                Logger::GetInstance().getcurrentTime());
            jsonMsg["privacyMode"] = true;
            if (!registerPrivacyMessage(jsonMsg, authenticatedUser, {receiveId}, false)) return;

            Json::Value forward = jsonMsg;
            forward["type"] = "message";
            forward["msgStatus"] = 1;
            sendToUsers({receiveId}, forward);

            Json::Value acknowledgement;
            acknowledgement["type"] = "delivery_ack";
            acknowledgement["msgId"] = jsonMsg["msgId"];
            acknowledgement["status"] = "sent";
            acknowledgement["privacyMode"] = true;
            conn->send(jsonString(acknowledgement));
            return;
        }
        Json::Value dbResult = chatService.insertChatRecord(jsonMsg);
        if (dbResult["code"].asInt() != 100)
        {
            conn->send(chatService.messageFailed(
                jsonMsg,
                dbResult.get("error", "message persistence failed").asString()));
            return;
        }
		jsonMsg["sessionId"] = dbResult["sessionId"];
		jsonMsg["sendTime"] = dbResult["sendTime"];
		jsonMsg["senderName"] = displayNameForUser(authenticatedUser);

        std::string receiveId = jsonMsg["receiveId"].asString();
        if (auto target = onlineTarget(receiveId))
            deliver(target, chatService.handleMessage(jsonMsg));
		conn->send(chatService.messageDelivered(jsonMsg));
        Json::Value pushExtras;
        pushExtras["eventType"] = "privateMessage";
        pushExtras["senderId"] = authenticatedUser;
        pushExtras["sessionId"] = jsonMsg["sessionId"];
        pushExtras["msgId"] = jsonMsg["msgId"];
        const std::string senderName = jsonMsg["senderName"].asString();
        const std::string preview = truncateUtf8(notificationBody(jsonMsg), 48);
        pushExtras["senderName"] = senderName;
        pushExtras["preview"] = preview;
        JPushService::pushToUsers(
            {receiveId}, senderName, preview, pushExtras);
        const auto sparkEv = spark::onDirectChatMessage(authenticatedUser, receiveId);
        if (sparkEv.emit) {
            sendToUsers({authenticatedUser}, sparkEv.forSender);
            sendToUsers({receiveId}, sparkEv.forReceiver);
        }
    }
    // 消息已读回执
    else if (msgType == "chatCallback")
    {
        ChatService chatService;
		if (connectedUserName(conn) != jsonMsg["sender"].asString()) return;
        const bool privacyReadHandled = markPrivacyMessageRead(
            jsonMsg, jsonMsg["sender"].asString());
        if (jsonMsg.get("privacyMode", false).asBool() || privacyReadHandled)
        {
            return;
        }
        std::string receiveId = jsonMsg["receiveId"].asString();
        std::string forward = chatService.messageRead(jsonMsg);
		if (forward.empty()) return;
        deliver(onlineTarget(receiveId), forward);
    }
	// Unified private/group video-call signaling. RTC media remains on Agora;
	// this channel only coordinates invite/accept/reject/end state.
    else if (msgType == "callSignal")
    {
        const std::string authenticatedUser = connectedUserName(conn);
        const std::string claimedSender = jsonMsg["sender"].asString();
        const std::string action = jsonMsg["action"].asString();
        const std::string kind = jsonMsg["callKind"].asString();
        const std::string callId = jsonMsg["callId"].asString();
        const std::string channelName = jsonMsg["channelName"].asString();
        if (authenticatedUser.empty() || claimedSender != authenticatedUser ||
            callId.empty() || channelName.empty() || action.empty())
        {
            return;
        }

        Json::Value event = jsonMsg;
        event["type"] = "callSignal";
        event["sender"] = authenticatedUser;
        event["senderName"] = displayNameForUser(authenticatedUser);

        auto sendUnavailable = [&](const std::string& reason) {
            Json::Value failure = event;
            failure["action"] = "unavailable";
            failure["sender"] = "server";
            failure["senderName"] = "server";
            failure["receiver"] = authenticatedUser;
            failure["reason"] = reason;
            conn->send(jsonString(failure));
        };

        if (kind == "private")
        {
            const std::string receiver = jsonMsg["receiver"].asString();
            if (receiver.empty() || receiver == authenticatedUser) return;
            if (action == "invite")
            {
                if (!FriendRelationDao().hasAcceptedRelation(
                        authenticatedUser, receiver))
                {
                    sendUnavailable("not_friends");
                    return;
                }
            }
            sendToUsers({receiver}, event);
            if (action == "invite")
            {
                Json::Value extras;
                extras["eventType"] = "videoCallInvite";
                extras["callId"] = callId;
                extras["callKind"] = "private";
                extras["channelName"] = channelName;
                extras["senderId"] = authenticatedUser;
                extras["senderName"] = displayNameForUser(authenticatedUser);
                extras["receiver"] = receiver;
                extras["time"] = event.get("time", Json::Int64(0));
                extras["token"] = event.get("token", "");
                JPushService::pushToUsers(
                    {receiver}, displayNameForUser(authenticatedUser),
                    "Incoming video call", extras);
            }
            return;
        }

        if (kind == "group")
        {
            const uint64_t groupId = jsonMsg["groupId"].asUInt64();
            if (groupId == 0 ||
                !GroupMemberDao().isUserInGroup(groupId, authenticatedUser))
            {
                sendUnavailable("not_group_member");
                return;
            }
            const auto members = GroupMemberDao().getMembersByGroup(groupId);
            std::unordered_set<std::string> targets;
            const std::string receiver = jsonMsg["receiver"].asString();
            if ((action == "accept" || action == "reject" ||
                 action == "busy") && !receiver.empty())
            {
                const bool receiverInGroup = std::any_of(
                    members.begin(), members.end(),
                    [&receiver](const GroupMemberModel& member) {
                        return member.getUserId() == receiver;
                    });
                if (receiverInGroup) targets.insert(receiver);
            }
            else
            {
                for (const auto& member : members)
                {
                    if (member.getUserId() != authenticatedUser)
                        targets.insert(member.getUserId());
                }
            }
            if (targets.empty())
            {
                if (action == "invite") sendUnavailable("no_group_members");
                return;
            }
            sendToUsers(targets, event);
            if (action == "invite")
            {
                std::vector<std::string> targetList(targets.begin(), targets.end());
                Json::Value extras;
                extras["eventType"] = "groupVideoCallInvite";
                extras["callId"] = callId;
                extras["callKind"] = "group";
                extras["channelName"] = channelName;
                extras["senderId"] = authenticatedUser;
                extras["senderName"] = displayNameForUser(authenticatedUser);
                extras["groupId"] = Json::UInt64(groupId);
                extras["groupName"] = event.get("groupName", "Group video call");
                extras["time"] = event.get("time", Json::Int64(0));
                extras["token"] = event.get("token", "");
                JPushService::pushToUsers(
                    targetList,
                    jsonMsg.get("groupName", "Group video call").asString(),
                    "Group video call invitation", extras);
            }
        }
    }
	// 视频通话邀请
    else if (msgType == "videoCallInvite")
    {
        ChatService chatService;
		//被邀请方
        std::string receiveId = jsonMsg["receiver"].asString();
        std::string forward = chatService.handleVideoCallRequest(jsonMsg);
        deliver(onlineTarget(receiveId), forward);
        


    }
    // 视频通话同意
    else if (msgType == "videoCallAccept")
    {
        ChatService chatService;
		//主动发起视频通话方
        std::string receiveId = jsonMsg["receiver"].asString();
        std::string forward = chatService.handleVideoCallAccept(jsonMsg);
        deliver(onlineTarget(receiveId), forward);


    }
    // 视频通话拒绝
    else if (msgType == "videoCallReject")
    {
        ChatService chatService;
        //主动发起视频通话方
        std::string receiveId = jsonMsg["receiver"].asString();
        std::string forward = chatService.handleVideoCallReject(jsonMsg);
        deliver(onlineTarget(receiveId), forward);


    }
	//视频通话挂断
    else if (msgType == "videoCallHangup")
    {
        ChatService chatService;
        //对方
        std::string receiveId = jsonMsg["receiver"].asString();
        std::string forward = chatService.handleVideoCallEnd(jsonMsg);
        deliver(onlineTarget(receiveId), forward);
    }
    // 群聊消息处理
    else if (msgType == "groupChat")
    {
		try
		{
			if (jsonMsg["msgType"].asInt() == 6)
			{
				Json::Value failure = jsonMsg;
				failure["type"] = "groupChatCallback";
				failure["code"] = 101;
				failure["clientMsgId"] = jsonMsg["msgId"];
				failure["error"] = "system group messages are server-only";
				conn->send(jsonString(failure));
				return;
			}
			GroupService groupService;
			std::string sender = jsonMsg["sendUserId"].asString();
		if (connectedUserName(conn) != sender)
		{
			Json::Value failure = jsonMsg;
			failure["type"] = "groupChatCallback";
			failure["code"] = 101;
			failure["clientMsgId"] = jsonMsg["msgId"];
			failure["error"] = "invalid sender";
			conn->send(jsonString(failure));
			return;
		}
		int groupId = jsonMsg["receiveId"].asInt();
        std::vector<std::string> userIds;
        if (jsonMsg.get("privacyMode", false).asBool())
        {
            userIds = groupService.getUserIds(groupId);
            if (groupId <= 0 || std::find(userIds.begin(), userIds.end(), sender) == userIds.end()) return;
            if (GroupMemberDao().isMemberMuted(static_cast<uint64_t>(groupId), sender)) {
                Json::Value failure = jsonMsg;
                failure["type"] = "groupChatCallback";
                failure["code"] = 103;
                failure["clientMsgId"] = jsonMsg["msgId"];
                failure["error"] = "sender is muted in this group";
                conn->send(jsonString(failure));
                return;
            }
			std::unordered_set<std::string> onlineRecipients;
			{
				std::lock_guard<std::mutex> lock(connMutex);
				for (const auto& member : userIds)
				{
					if (member == sender) continue;
					const auto it = onlineUsers.find(member);
					if (it != onlineUsers.end() && it->second && it->second->connected())
						onlineRecipients.insert(member);
				}
			}
			jsonMsg["sendTime"] = Json::UInt64(
				Logger::GetInstance().getcurrentTime());
			jsonMsg["privacyMode"] = true;
			if (!onlineRecipients.empty())
				if (!registerPrivacyMessage(jsonMsg, sender, onlineRecipients, true)) return;
			Json::Value forward = jsonMsg;
			forward["type"] = "groupChat";
			forward["code"] = 100;
			sendToUsers(onlineRecipients, forward);
			Json::Value acknowledgement = forward;
			acknowledgement["type"] = "groupChatCallback";
			acknowledgement["clientMsgId"] = jsonMsg["msgId"];
			conn->send(jsonString(acknowledgement));
			if (onlineRecipients.empty())
			{
				PrivacyMessageState emptyState;
				emptyState.messageKey = messageKey(jsonMsg["msgId"]);
				emptyState.messageId = jsonMsg["msgId"];
				emptyState.senderId = sender;
				emptyState.isGroup = true;
				sendPrivacyDestroy(
					emptyState, {sender}, "no_online_recipients");
			}
			return;
		}
		Json::Value result = groupService.handleGroupMessage(jsonMsg, &userIds);
		if (result["code"].asInt() != 100)
		{
			result["type"] = "groupChatCallback";
			conn->send(jsonString(result));
			return;
		}
		const auto group = GroupChatDao().getGroupById(
			static_cast<uint64_t>(groupId));
		const std::string groupName = group.getGroupName().empty()
			? std::string("群聊") : group.getGroupName();
		const std::string senderName = displayNameInGroup(
			static_cast<uint64_t>(groupId), sender);
		result["groupName"] = groupName;
		result["senderName"] = senderName;
		std::string forwardStr = jsonString(result);
        std::vector<WebSocketConnectionPtr> targets;
        targets.reserve(userIds.size());
        {
            std::lock_guard<std::mutex> lock(connMutex);
            for (const auto& member : userIds) {
                if (member == sender) continue;
                auto it = onlineUsers.find(member);
                if (it != onlineUsers.end()) targets.push_back(it->second);
            }
        }
        for (const auto& target : targets) deliver(target, forwardStr);
		Json::Value acknowledgement = result;
		acknowledgement["type"] = "groupChatCallback";
		conn->send(jsonString(acknowledgement));
        Json::Value pushExtras;
        pushExtras["eventType"] = "groupMessage";
        pushExtras["groupId"] = groupId;
        pushExtras["senderId"] = sender;
        pushExtras["msgId"] = result["msgId"];
        const std::string preview = truncateUtf8(notificationBody(result), 42);
        pushExtras["groupName"] = groupName;
        pushExtras["senderName"] = senderName;
        pushExtras["preview"] = preview;
        std::vector<std::string> pushRecipients;
        for (const auto& member : userIds)
            if (member != sender) pushRecipients.push_back(member);
        JPushService::pushToUsers(
            pushRecipients, groupName, senderName + u8"：" + preview, pushExtras);
		}
		catch (const std::exception& e)
		{
			Logger::GetInstance().error(std::string("groupChat failed: ") + e.what());
			Json::Value failure = jsonMsg;
			failure["type"] = "groupChatCallback";
			failure["code"] = 101;
			failure["clientMsgId"] = jsonMsg["msgId"];
			failure["error"] = "group message processing failed";
			if (conn && conn->connected()) conn->send(jsonString(failure));
		}
		catch (...)
		{
			Logger::GetInstance().error("groupChat failed: unknown exception");
		}
        return;

    }
	// 群消息已读回执
    else if (msgType == "groupChatCallback")
    {
		try
		{
			GroupService groupService;
			const std::string reader = jsonMsg["sender"].asString();
			if (connectedUserName(conn) != reader) return;
			const bool privacyReadHandled = markPrivacyMessageRead(jsonMsg, reader);
			if (jsonMsg.get("privacyMode", false).asBool() || privacyReadHandled)
			{
				return;
			}
		const int groupId = jsonInt(jsonMsg.get(
			"groupId", jsonMsg.get("sessionId", jsonMsg.get("receiveId", 0))));
		const auto memberIds = groupService.getUserIds(groupId);
		if (std::find(memberIds.begin(), memberIds.end(), reader) == memberIds.end()) return;
        //反馈给receiveId 他的消息已读
        std::string receiveId = jsonMsg["receiveId"].asString();
		std::string forward = groupService.groupMessageRead(jsonMsg);
        deliver(onlineTarget(receiveId), forward);
		}
		catch (const std::exception& e)
		{
			Logger::GetInstance().error(std::string("groupChatCallback failed: ") + e.what());
		}
		catch (...)
		{
			Logger::GetInstance().error("groupChatCallback failed: unknown exception");
		}
        return;

    }
    // 用户进入群聊后按消息水位批量清除未读，并广播给在线群成员。
    else if (msgType == "groupChatRead")
    {
		try
		{
			const std::string reader = jsonMsg["reader"].asString();
			if (reader.empty() || connectedUserName(conn) != reader) return;
			const int groupId = jsonInt(jsonMsg.get("groupId", jsonMsg["sessionId"]));
			const uint64_t readThroughMsgId =
				jsonMsg["readThroughMsgId"].asUInt64();
			if (groupId <= 0 || readThroughMsgId == 0) return;

			GroupService groupService;
			const auto memberIds = groupService.getUserIds(groupId);
			if (std::find(memberIds.begin(), memberIds.end(), reader) ==
				memberIds.end()) return;

			const Json::Value result = groupService.markGroupMessagesRead(
				reader, static_cast<uint64_t>(groupId), readThroughMsgId);
			const std::string forward = jsonString(result);
			std::vector<WebSocketConnectionPtr> recipients;
			{
				std::lock_guard<std::mutex> lock(connMutex);
				for (const auto& member : memberIds)
				{
					const auto it = onlineUsers.find(member);
					if (it != onlineUsers.end() && it->second &&
						it->second->connected())
					{
						recipients.push_back(it->second);
					}
				}
			}
			for (const auto& recipient : recipients)
			{
				recipient->send(forward);
			}
		}
		catch (const std::exception& e)
		{
			Logger::GetInstance().error(std::string("groupChatRead failed: ") + e.what());
		}
		catch (...)
		{
			Logger::GetInstance().error("groupChatRead failed: unknown exception");
		}
		return;
    }
   
    
	
}

void ChatWSServer::handleConnectionClosed(const WebSocketConnectionPtr& conn)
{
    const auto identity = conn->getContext<Identity>();
    if (identity && identity->lane == Stream) {
        std::lock_guard<std::mutex> lock(connMutex);
        const auto it = gameLinks.find(identity->user);
        if (it != gameLinks.end()) {
            auto& link = it->second[1];
            if (link.udp && link.socket.lock()==conn) {
                gameudp::revoke(identity->user);
                link.udp=false;
            }
        }
        return;
    }
    if (!identity || identity->lane != Chat) return;
    std::string disconnectedUser;
    GamePresence::Viewers viewers;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        auto it = onlineUsers.find(identity->user);
        if (it == onlineUsers.end() || it->second != conn) return;
        disconnectedUser = it->first;
        viewers = gamePresence.disconnect(disconnectedUser);
        revokeLinks(disconnectedUser);
        HeartbeatManager::GetInstance().disconnected(disconnectedUser);
        onlineUsers.erase(it);
    }
    refreshProfiles(viewers, disconnectedUser);
}

void ChatWSServer::broadcastPresence(const std::string& userName,
                                     bool isOnline)
{
    std::vector<UserInfo> friends;
    FriendRelationDao().getAllFriendWithUserId(userName, 1, friends);

    std::vector<WebSocketConnectionPtr> recipients;
    {
        std::lock_guard<std::mutex> lock(connMutex);
        if ((onlineUsers.count(userName) != 0) != isOnline) return;
        recipients.reserve(friends.size());
        for (const auto& friendInfo : friends)
        {
            const auto it = onlineUsers.find(friendInfo.getUserAccount());
            if (it != onlineUsers.end() && it->second &&
                it->second->connected())
            {
                recipients.push_back(it->second);
            }
        }
    }

    Json::Value event(Json::objectValue);
    event["type"] = "presence";
    event["userName"] = userName;
    event["onlineStatus"] = isOnline;
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    const std::string payload = Json::writeString(writer, event);
    for (const auto& recipient : recipients)
    {
        deliver(recipient, payload);
    }
}
