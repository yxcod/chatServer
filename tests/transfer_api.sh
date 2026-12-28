#!/bin/sh
# Exercise the actual transfer request handler against isolated storage.
# The HTTP adapter and group membership/metadata DAO are local fixtures.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.cpp" <<'CPP'
#include "AccessPolicy.h"
#include "LargeTransfer.h"
#include "MediaStorage.h"
#include <algorithm>
#include <cassert>
#include <cctype>
#include <json/json.h>
#include <map>
#include <iostream>
using namespace std;
struct Request {
    string actor="alice", digest, bytes;
    map<string,string> query;
    Request* attributes() {return this;}
    template<typename T> T get(string key) {assert(key=="verified-actor");return actor;}
    string getParameter(string k){return query[k];}
    string getHeader(string k){assert(k=="X-File-SHA256");return digest;}
    string_view body(){return bytes;}
};
using HttpRequestPtr=shared_ptr<Request>;
using HttpResponsePtr=Json::Value;
struct HttpResponse {
    static Json::Value newHttpJsonResponse(const Json::Value& v){return v;}
};
static bool allowed=true;
struct GroupMemberDao {
    bool isUserInGroup(uint64_t g,string actor) {return allowed && g==3 && actor=="alice";}
};
struct GroupResourceController {
    static Json::Value commitTransfer(uint64_t group,int type,string actor,string name,filesystem::path file) {
        assert(group==3 && actor=="alice" && type==2 && name=="演示 文件.MOV");
        assert(filesystem::is_regular_file(file));
        Json::Value v;v["storedName"]=file.filename().string();return v;
    }
};
media::Storage fixture(filesystem::current_path(),[]{return vector<media::Disk>{};},
    [](const media::Path&){return media::reserve*2;});
const filesystem::path kVideoRoot="videoData", kChatFileRoot="fileData";
CPP
sed -n '/bool isSafePathSegment(/,/^	}/p; /std::string lowercase(/,/^	}/p; /HttpResponsePtr transferRequest(/,/^}/p' FilesController.cpp |
    sed 's/media::storage().transfer/fixture.transfer/' >> "$tmp/test.cpp"
cat >> "$tmp/test.cpp" <<'CPP'
int main() {
    fixture.start();
    auto req=make_shared<Request>();
    auto& q=req->query;
    const string data("1234ftyp\0\1\2\3",12);
    req->digest=transfer::hash(data);
    q={{"op","status"},{"kind","album"},{"name","演示 文件.MOV"},{"offset","0"},
       {"size","12"},{"userName","alice"},{"request",transfer::hash("request-1")},{"groupId","3"}};
    auto fail=[&](int status) {
        try {transferRequest(req);assert(false);}
        catch(int code) {assert(status==code);}
    };
    req->actor="bob";fail(403);req->actor="alice";
    q["privacy"]="1";fail(403);q.erase("privacy");
    q["size"]="4294967297";fail(413);q["size"]="12";
    q["name"]="../oops";fail(400);q["name"]="演示 文件.MOV";
    q["request"]="bad";fail(400);q["request"]=transfer::hash("request-1");
    assert(transferRequest(req)["offset"].asUInt64()==0);
    q["op"]="append";
    req->bytes=data;
    auto ack=transferRequest(req);
    assert(ack["offset"].asUInt64()==12 && !ack["complete"].asBool());
    req->bytes.clear();q["op"]="finish";q["offset"]="12";
    allowed=false;fail(403);
    allowed=true;
    const auto done=transferRequest(req);
    assert(done["complete"].asBool() && done["sha256"].asString()==req->digest);
    assert(done==transferRequest(req));
    q["kind"]="file";q["name"]="alice_1.bin";q["op"]="append";q["offset"]="0";
    req->bytes=data;assert(transferRequest(req)["offset"].asUInt64()==12);
    q["op"]="finish";req->bytes.clear();q["offset"]="12";
    assert(transferRequest(req)["complete"].asBool());
    assert(transfer::fileHash(fixture.find("fileData/alice/alice_1.bin"))==req->digest);
    cout<<"transfer API fixtures: OK\n";
}
CPP
${CXX:-c++} -std=c++17 -pthread -I. -I/opt/homebrew/include -L/opt/homebrew/lib MediaStorage.cpp "$tmp/test.cpp" -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" -lcrypto -ljsoncpp -o "$tmp/test"
cd "$tmp"
./test
