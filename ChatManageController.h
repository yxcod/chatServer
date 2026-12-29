#pragma once

#include <drogon/HttpController.h>
#include <drogon/WebSocketController.h>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <vector>
#include <json/json.h>
#include "ChatService.h"
#include "JwtTokenUtil.h"
#include "UserInfoService.h"
#include "GroupService.h"
using namespace drogon;

// 全局存储在线用户的WebSocket连接（key: userName/userId）
// 这里只声明，定义在 ChatManageController.cpp 中
extern std::unordered_map<std::string, WebSocketConnectionPtr> onlineUsers;
extern std::mutex connMutex;

class ChatWSServer : public WebSocketController<ChatWSServer>
{
public:
    static void notifySystemNotices(const std::vector<std::string>& accounts) noexcept;
    static void notifySparkEvent(const std::string& userId, const Json::Value& event) noexcept;
    static void publishPoints(const std::vector<std::string>& users, Json::Value message);
    static bool mayReadPrivate(const std::string& actor, const std::string& owner,
                               const std::string& name, int type);
    WS_PATH_LIST_BEGIN
        WS_PATH_ADD("/api/chat");
        WS_PATH_ADD("/api/game");
    WS_PATH_LIST_END

    friend class HeartbeatManager;

    static std::vector<std::string> onlineAccounts();
    static std::unique_lock<std::shared_mutex> tryLockOffline(const std::string& account);
    static void disconnectForSafety();
    static void revokeAccount(const std::string& account);
    // 按用户关闭 WebSocket 连接
    static void closeConnectionByUser(const std::string& userName, bool invalidate = false, bool onlyExpired = false);

    // 通知在线群成员：群主或管理员已删除该群全部聊天记录。
    static void notifyGroupHistoryDeleted(
        const std::vector<std::string>& memberIds,
        uint64_t groupId,
        const std::string& operatorId);

    static void notifyGroupMembersRemoved(
        const std::vector<std::string>& removedUserIds,
        uint64_t groupId,
        const std::string& operatorId);

    static void notifyGroupMemberRoleUpdated(
        const std::vector<std::string>& memberIds,
        uint64_t groupId,
        const std::string& targetUserId,
        uint8_t role,
        const std::string& operatorId);

    static void notifyGroupMemberMuteUpdated(
        const std::vector<std::string>& memberIds,
        uint64_t groupId,
        const std::string& targetUserId,
        bool muted,
        const std::string& operatorId);

    static void notifyGroupSystemMessages(
        const std::vector<std::string>& memberIds,
        const Json::Value& messages);

    static void notifyFriendRequestUpdated(
        const std::vector<std::string>& userIds,
        const Json::Value& request,
        const std::string& action);

    static void notifyAutomaticFriendGreeting(
        const std::string& recipientId,
        const Json::Value& greeting);

    static void notifyMomentInteraction(
        const std::string& recipientId,
        const Json::Value& notification);

    // WebSocketController 接口实现
    void handleNewConnection(const HttpRequestPtr& req,
        const WebSocketConnectionPtr& conn) override;

    void handleNewMessage(const WebSocketConnectionPtr& conn,
        std::string&& message,
        const WebSocketMessageType& type) override;

    void handleConnectionClosed(const WebSocketConnectionPtr& conn) override;
    

private:
    static void broadcastPresence(const std::string& userName, bool isOnline);

    static void processMessage(const WebSocketConnectionPtr& conn, Json::Value& jsonMsg, const std::string& msgType);
};
