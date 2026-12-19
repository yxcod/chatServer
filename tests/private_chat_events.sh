#!/bin/sh
# Compile the production serializers and friend deletion handler with test sinks.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include <cassert>
#include <algorithm>
#include <functional>
#include <sstream>
#include <vector>
#include <json/json.h>
struct ChatRecord {
    enum class MsgType { TEXT, IMAGE };
    std::string text, extra;
    MsgType type = MsgType::TEXT;
    const std::string& getMsgContent() const { return text; }
    const std::string& getExtendInfo() const { return extra; }
    MsgType getMsgType() const { return type; }
    std::string getSendUserId() const { return "alice"; }
    std::string getReceiveId() const { return "bob"; }
    void setMsgContent(std::string s) { text = s; }
    void setExtendInfo(std::string s) { extra = s; }
};
CPP
sed -n '/^constexpr char callBodyMarker/,/^int toClientMessageType/{ /^int toClientMessageType/!p; }' ChatService.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
struct Request {
    Json::Value data;
    Json::Value* getJsonObject() { return &data; }
};
using HttpRequestPtr = Request*;
using HttpResponsePtr = Json::Value;
struct HttpResponse { static Json::Value newHttpJsonResponse(Json::Value v) {return v;} };
struct Logger {
    static Logger GetInstance() {return {};}
    void debugJson(Json::Value) {}
};
int code, notifications;
struct FriendRelationService {
    Json::Value deleteFriend(Json::Value) { Json::Value v; v["code"]=code; return v; }
};
struct ChatWSServer {
    static void notifyFriendRequestUpdated(const std::vector<std::string>& ids,
        const Json::Value& event, const std::string& action) {
        assert(ids.size()==2 && ids[0]=="alice" && ids[1]=="bob");
        assert(event["fromUserId"]=="alice" && event["toUserId"]=="bob");
        assert(action=="deleted");
        ++notifications;
    }
};
CPP
sed -n '/void deleteFriend(const HttpRequestPtr/,/^	}/p' FriendController.h >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int jsonInt(const Json::Value& value) { return value.asInt(); }
CPP
sed -n '/^std::string notificationBody(/,/^}/p' ChatManageController.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int main() {
    Json::Value invite;
    invite["msgType"] = 1;
    invite["msgContent"] = u8"[游戏邀请] 全信对决\nbigchat://game/arena/room";
    assert(notificationBody(invite) == u8"[游戏邀请] 全信对决");
    assert(invite["msgContent"].asString().find("bigchat://") != std::string::npos);
    invite["msgContent"] = "ordinary\nmessage";
    assert(notificationBody(invite) == "ordinary\nmessage");
    invite["privacyMode"] = true;
    assert(notificationBody(invite) == u8"[隐私信息]");
    Request req;
    req.data["fromUserName"]="alice";
    req.data["toUserName"]="bob";
    for(int result : {101,100}) {
        code = result;
        deleteFriend(&req, [](const auto& v){assert(v["code"]==code);});
        assert(notifications==(result==100 ? 1 : 0));
    }
    for(const char* metadata : {R"({"kind":"friend_verification"})",
        R"({"quote":{"messageId":1234567890123456,"preview":"old text"}})",
        R"({"kind":"video_call","outcome":"missed","callerId":"alice","peerId":"bob"})"}) {
        ChatRecord record{u8"测试 🧊", metadata};
        auto original = record;
        packPrivateBody(record);
        assert(record.extra.size()<=8);
        if(record.extra==extensionBodyMarker) record.extra=R"({"ex": 1})";
        Json::Value row, expected, actual;
        writePrivateBody(record,row);
        assert(row["content"]==original.text);
        assert(parseObject(original.extra,expected));
        assert(parseObject(row["extendInfo"].asString(),actual));
        assert(expected==actual);
        writePrivateBody(original,row);
        assert(row["extendInfo"]==metadata);
    }
    ChatRecord plain{"hi","{}"};
    packPrivateBody(plain);
    assert(plain.text=="hi" && plain.extra=="{}");
    ChatRecord media{"image.jpg",R"({"quote":{}})",ChatRecord::MsgType::IMAGE};
    packPrivateBody(media);
    assert(media.text=="image.jpg");
}
CPP
if command -v pkg-config >/dev/null && pkg-config --exists jsoncpp; then
    set -- $(pkg-config --cflags --libs jsoncpp)
elif command -v brew >/dev/null; then
    prefix=$(brew --prefix jsoncpp)
    set -- "-I$prefix/include" "-L$prefix/lib" -ljsoncpp
else
    set -- -ljsoncpp
fi
${CXX:-c++} -std=c++17 -I. "$tmp/check.cpp" "$@" -o "$tmp/check"
"$tmp/check"
