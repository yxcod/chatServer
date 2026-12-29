#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.cpp" <<'CPP'
#include "AccessPolicy.h"
#include "AdminModel.h"
#include <set>
#include <cassert>
#include <optional>
#include <memory>
#include <map>
#include <json/json.h>
using namespace std;
struct Request {
    string route;
    shared_ptr<Json::Value> body = make_shared<Json::Value>();
    map<string,string> query;
    string path() const {return route;}
    auto getJsonObject() const {return body;}
    string getParameter(string name){return query[name];}
    Request* attributes(){return this;}
    template<typename T> T get(string){return false;}
};
namespace drogon { using HttpRequestPtr = shared_ptr<Request>; }
struct GroupMemberDao {
    optional<int> getActiveMemberRole(uint64_t group,string actor) {
        if(group!=42 || actor=="outside") return nullopt;
        return actor=="manager" ? 1 : 0;
    }
};
bool allowMedia(const drogon::HttpRequestPtr&,string actor,string owner,string name,int type) {
    return actor=="member" && owner=="author" && name=="photo.jpg" && type==2;
}
using namespace consoleapp;
using Value = Json::Value;
struct AdminDao {
    static ReportResult submitReport(string actor,string target,string category,string text,Millis now) {
        assert(actor=="sender" && target=="target" && category=="冒充他人" && text=="details" && now==123);
        return ReportResult::accepted;
    }
};
CPP
sed -n '/^std::string field(/,/^}/p; /^void require(/,/^}/p; /^Value submitReport(/,/^}/p' AdminService.cpp >> "$tmp/test.cpp"
sed -n '/^bool allowRequest(/,/^}/p' AdminService.cpp >> "$tmp/test.cpp"
cat >> "$tmp/test.cpp" <<'CPP'
int main() {
    using namespace access_policy;
    assert(anonymous("/api/games/content") && !anonymous("/api/games/content/admin") && !anonymous("/api/points"));
    Value report;
    report["target"]="target";
    report["description"]="details";
    report["category"]="冒充他人";
    assert(submitReport(report,"sender",123)["code"].asInt()==100);
    auto rejects=[&](Value q,string actor="sender"){
        try { submitReport(q,actor,123); } catch(int code) { return code==400; }
        return false;
    };
    assert(rejects(report,"") && rejects(report,"target"));
    report["reporter"]="forged"; assert(rejects(report));
    report.removeMember("reporter");
    report["description"]=string(801,'x'); assert(rejects(report));
    report["description"]="details";
    report["category"]="unknown"; assert(rejects(report));
    assert(anonymous("/api/user/login") && !anonymous("/api/user/userInfo"));
    assert(!anonymous("/api/user/passwordModify") && !protectedRoute("/api/bigFile/download"));
    assert(!protectedRoute("/api/unknown") && !protectedRoute("/api/admin/v1"));
    assert(pairMatches("a","b","b","a") && !pairMatches("a","b","c","a"));
    assert(!safeSegment("..") && !safeSegment("a/b") && !safeSegment("a:b"));
    assert(!groupNumber("001") && !groupNumber("1x") && groupNumber("42")==42);
    assert(cleanMediaUrl("https://h/api/image/download?key=x&a=1&key=y&a=2")==
        "https://h/api/image/download?a=1&a=2");
    auto req=make_shared<Request>();
    auto& body=*req->body;
    for(string path : {"/api/chat/conversation","/api/friend/requests","/api/push/register",
        "/api/location/update","/api/user/userInfoModify","/api/group/resource/delete"}) {
        req->route=path;
        body["userName"]="member";
        assert(allowRequest(req,"member") && !allowRequest(req,"other") && !allowRequest(req,""));
    }
    for (string path : {"/api/moment/comment/delete", "/api/space/message/delete"}) {
        req->route=path;
        assert(!anonymous(path) && !allowRequest(req,"") && allowRequest(req,"member"));
    }
    req->route="/api/transfer";
    req->query["userName"]="member";
    assert(!anonymous(req->route) && !allowRequest(req,"") && allowRequest(req,"member"));
    assert(!allowRequest(req,"other"));
    req->query["privacy"]="1";
    assert(!allowRequest(req,"member"));
    req->query.clear();
    req->route="/api/system/notices";
    assert(!anonymous(req->route) && !allowRequest(req,"") && allowRequest(req,"member"));
    req->route="/api/report/submit";
    assert(!anonymous(req->route) && !allowRequest(req,"") && allowRequest(req,"member"));
    req->route="/api/friend/friendApply";
    body["fromUserId"]="author";
    assert(!allowRequest(req,"member") && allowRequest(req,"author"));
    req->route="/api/group/getGroupMember";
    body["groupId"]=42;
    assert(!allowRequest(req,"outside") && allowRequest(req,"member"));
    req->route="/api/group/updateGroupInfo";
    assert(!allowRequest(req,"member"));
    body["userName"]="manager";
    assert(allowRequest(req,"manager"));
    req->route="/api/group/resource/download";
    req->query["userName"]="member";
    assert(!allowRequest(req,"other") && allowRequest(req,"member"));
    req->route="/api/image/upload";
    req->query={{"userName","42"},{"imageName","head_123.jpg"}};
    assert(allowRequest(req,"manager") && !allowRequest(req,"member"));
    req->query={{"userName","author"},{"imageName","photo.jpg"}};
    assert(!allowRequest(req,"manager") && allowRequest(req,"author"));
    req->route="/api/image/download";
    assert(allowRequest(req,"member") && !allowRequest(req,"outside"));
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
${CXX:-c++} -std=c++17 -I. "$tmp/test.cpp" "$@" -o "$tmp/check"
"$tmp/check"
