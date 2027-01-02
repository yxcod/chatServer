#pragma once
#include <string>
#include <string_view>
#include <cstdint>
#include <charconv>

namespace access_policy {
using View = std::string_view;
inline bool anonymous(View p) {
    return p == "/hello" || p == "/api/games/content" || p == "/api/safety/status" ||
        p == "/api/user/login" || p == "/api/user/register" ||
        p == "/api/user/requestRecoveryCode" || p == "/api/user/recoverPassword" ||
        p == "/api/user/passwordReset";
}
// Exact spelling matters even when the router accepts case variants.
// New handlers need an explicit policy before they become reachable.
inline bool protectedRoute(View path) {
    static constexpr View routes[] = {
        "/api/audio/download",
        "/api/audio/transcribe",
        "/api/audio/upload",
        "/api/blacklist/add",
        "/api/blacklist/list",
        "/api/blacklist/remove",
        "/api/blacklist/status",
        "/api/calls/rtc-token",
        "/api/chat/chatMessages",
        "/api/chat/conversation",
        "/api/chat/deleteChatHistory",
        "/api/chat/unReadMessage",
        "/api/file/download",
        "/api/file/upload",
        "/api/friend/delete",
        "/api/friend/friendApply",
        "/api/friend/handleRequest",
        "/api/friend/recentAgreedRequests",
        "/api/friend/requests",
        "/api/friend/updateRemark",
        "/api/games/history/sync",
        "/api/group/addGroup",
        "/api/group/createGroup",
        "/api/group/deleteGroupChatHistory",
        "/api/group/getGroupMember",
        "/api/group/getGroups",
        "/api/group/groupChatRecord",
        "/api/group/groupConversation",
        "/api/group/minuGroup",
        "/api/group/resource/cover",
        "/api/group/resource/cover/upload",
        "/api/group/resource/delete",
        "/api/group/resource/download",
        "/api/group/resource/list",
        "/api/group/resource/upload",
        "/api/group/updateGroupInfo",
        "/api/group/updateGroupMemberInfo",
        "/api/image/download",
        "/api/image/upload",
        "/api/media/capacity",
        "/api/location/clear",
        "/api/location/distance",
        "/api/location/update",
        "/api/merchantReview/add",
        "/api/merchantReview/comment",
        "/api/merchantReview/comment/remove",
        "/api/merchantReview/images",
        "/api/merchantReview/list",
        "/api/merchantReview/reaction",
        "/api/merchantReview/remove",
        "/api/moment/comment",
        "/api/moment/comment/delete",
        "/api/moment/delete",
        "/api/moment/notifications",
        "/api/moment/notifications/readAll",
        "/api/moment/notifications/unreadCount",
        "/api/moment/ownList",
        "/api/moment/publish",
        "/api/moment/toggleLike",
        "/api/moment/userList",
        "/api/push/appState",
        "/api/push/register",
        "/api/push/unregister",
        "/api/report/submit", "/api/points", "/api/spark", "/api/system/notices", "/api/square", "/api/plan", "/api/circle", "/api/flash", "/api/transfer", "/api/drive", "/api/drive/download",
        "/api/star-shop/pack/file",
        "/api/star-shop/effect-pack/file",
        "/api/space/detail",
        "/api/space/message/add",
        "/api/space/message/delete",
        "/api/space/played",
        "/api/space/updateCover",
        "/api/user/deleteAccount",
        "/api/user/passwordModify",
        "/api/user/userInfo",
        "/api/user/userInfoModify",
        "/api/video/download",
        "/api/video/upload",
    };
    for (const auto route : routes) if (route == path) return true;
    return false;
}
inline std::string cleanMediaUrl(std::string url) {
    const auto start = url.find('?');
    if (start == std::string::npos || url.substr(0,start).find("/download") == std::string::npos)
        return url;
    std::string result = url.substr(0,start);
    const auto fragment = url.find('#', start);
    View query(url.data()+start+1, (fragment == std::string::npos ? url.size() : fragment)-start-1);
    while (!query.empty()) {
        const auto next = query.find('&');
        const auto part = query.substr(0,next);
        if (!part.empty() && part.substr(0,part.find('=')) != "key") {
            result += result.size() == start ? '?' : '&';
            result.append(part);
        }
        if (next == View::npos) break;
        query.remove_prefix(next+1);
    }
    if (fragment != View::npos) result += url.substr(fragment);
    return result;
}
// Fields denoting an actor, never a target profile, attachment owner or group member.
inline const char* actorField(View p) {
    if (p == "/api/friend/friendApply") return "fromUserId";
    if (p == "/api/friend/delete") return "fromUserName";
    if (p == "/api/group/createGroup") return "createUserName";
    if (p.substr(0,12) == "/api/friend/" || p.substr(0,10) == "/api/chat/" ||
        p.substr(0,10) == "/api/push/" || p.substr(0,14) == "/api/location/" ||
        p == "/api/user/userInfoModify" || p == "/api/user/passwordModify" ||
        p == "/api/group/getGroups" || p == "/api/group/groupConversation" ||
        p == "/api/group/updateGroupInfo" || p == "/api/group/deleteGroupChatHistory" ||
        p == "/api/group/resource/delete") return "userName";
    return nullptr;
}
inline uint64_t positiveId(View s) {
    if (s.empty() || s.front()=='0') return 0;
    uint64_t id = 0;
    const auto r = std::from_chars(s.data(), s.data()+s.size(), id);
    return r.ec == std::errc{} && r.ptr == s.data()+s.size() ? id : 0;
}
inline uint64_t groupNumber(View s) { return positiveId(s); }
inline bool pairMatches(View a, View b, View actor, View other) {
    return !actor.empty() && !other.empty() && actor != other &&
        ((a == actor && b == other) || (b == actor && a == other));
}
inline bool safeSegment(View s) {
    if (s.empty() || s.size()>255 || s.back()=='.' || s.back()==' ') return false;
    for (unsigned char c : s)
        if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':') return false;
    return true;
}
}
