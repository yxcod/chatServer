#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include <cassert>
#include <json/json.h>
#include <string>
#include <vector>
CPP
sed -n '/^void setChatIntent(/,/^}/p' JPushService.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int main() {
    Json::Value a, e;
    e["eventType"]="privateMessage";
    e["senderId"]="alice-01";
    e["preview"]="private";
    setChatIntent(a,e,{"bob"});
    auto url=a["intent"]["url"].asString();
    assert(url.find("component=com.yxcod.bigchat/com.example.flutter_base.MainActivity;S.bcOwner=bob;S.bcPeer=alice-01;end")!=std::string::npos);
    assert(url.find("private")==std::string::npos);
    a.clear();
    setChatIntent(a,e,{"bad;end"});
    assert(!a.isMember("intent"));
    e["eventType"]="groupMessage";
    e["groupId"]=42;
    setChatIntent(a,e,{"bob"});
    assert(a["intent"]["url"].asString().find(";S.bcGroup=42;end")!=std::string::npos);
    a.clear();
    e["groupId"]="42;end";
    setChatIntent(a,e,{"bob"});
    assert(!a.isMember("intent"));
    e["eventType"]="friendRequest";
    setChatIntent(a,e,{"bob"});
    assert(!a.isMember("intent"));
}
CPP
if command -v pkg-config >/dev/null && pkg-config --exists jsoncpp; then
    flags=$(pkg-config --cflags --libs jsoncpp)
else
    flags="-I/opt/homebrew/include -L/opt/homebrew/lib -ljsoncpp"
fi
c++ -std=c++17 "$tmp/check.cpp" $flags -o "$tmp/check"
"$tmp/check"
