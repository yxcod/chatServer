#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include <cassert>
#include <map>
#include <tuple>
#include <unordered_set>
#include "PushDeviceRegistrationModel.h"
#include <json/json.h>
#include <string>
#include <vector>
CPP
sed -n '/^void setChatIntent(/,/^}/p' JPushService.cpp >> "$tmp/check.cpp"
sed -n '/^std::vector<Json::Value> notificationBatches(/,/^}/p' JPushService.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int main() {
    PushDeviceRegistrationModel phone, sandbox, prod, muted;
    phone.setRegistrationId("a");
    phone.setSoundEnabled(false);
    sandbox.setPlatform("ios_dev");
    sandbox.setRegistrationId("dev");
    prod.setPlatform("ios");
    prod.setRegistrationId("prod");
    prod.setSoundEnabled(false);
    muted.setRegistrationId("off");
    muted.setBannerEnabled(false);
    Json::Value a, e;
    e["eventType"]="groupMessage";
    e["groupId"]=42;
    auto batches=notificationBatches({phone, sandbox, prod, muted, phone},
        {"bob"}, "title", "body", e, true, true);
    assert(batches.size()==3);
    for(const auto& b : batches) {
        const auto& ids=b["audience"]["registration_id"];
        assert(ids.size()==1);
        auto id=ids[0].asString();
        if(id=="a") {
            assert(b["platform"][0]=="android");
            assert(b["notification"]["android"]["alert_type"]==2);
        } else {
            assert(id=="prod" || id=="dev");
            assert(b["platform"][0]=="ios");
            assert(b["options"]["apns_production"].asBool()==(id=="prod"));
            auto msg=b["notification"]["ios"];
            assert(msg["extras"]==e && msg["alert"]["body"]=="body");
            assert(msg["sound"].asString()==(id=="prod" ? "" : "default"));
        }
    }
    std::vector<PushDeviceRegistrationModel> many(1001);
    for(size_t i=0;i<many.size();++i) many[i].setRegistrationId(std::to_string(i));
    auto split=notificationBatches(many, {"bob"}, "title", "body", e, true, true);
    assert(split.size()==2 && split[1]["audience"]["registration_id"].size()==1);
    e.clear();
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
c++ -I. -std=c++17 "$tmp/check.cpp" $flags -o "$tmp/check"
"$tmp/check"

# Execute the actual filter with legacy, renewed, suspended and signed-out devices.
python3 - <<'PYTEST'
import sqlite3, re, pathlib
source=pathlib.Path('PushDeviceRegistrationDao.cpp').read_text()
part=source[source.index('"WHERE enabled=1'):source.index('placeholders + ")"')]
predicate=''.join(re.findall(r'"([^"]*)"',part))+'?)'
db=sqlite3.connect(':memory:')
db.execute('create table d (enabled,appForeground,platform,deviceId,updatedAt,userName)')
db.executemany('insert into d values(?,?,?,?,?,?)',[
(1,1,'android','legacy',0,'a'), (1,1,'android','lease:old',0,'a'),
(1,1,'android','lease:new',101,'a'),(1,0,'android','bg',105,'a'),
(1,1,'ios','iphone',101,'a'),(0,0,'ios','off',0,'a'),(1,0,'android','other',0,'b')])
assert {r[0] for r in db.execute('select deviceId from d '+predicate,(100,'a'))}=={'lease:old','bg','iphone'}
PYTEST
