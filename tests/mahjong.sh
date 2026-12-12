#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
 Mahjong.cpp Arena.cpp GameRoomService.cpp XiangqiRules.cpp -x c++ - -ljsoncpp -o "$tmp/test" <<'CPP'
#include "GameRoomService.h"
#include "Mahjong.h"
#include <cassert>
#include <iostream>
int main() {
    using namespace mahjong;
    assert(wins({0,1,2,3,4,5,6,7,8,27,27,27,30,30}));
    assert(wins({0,0,2,2,5,5,12,12,21,21,32,32,33,33}));
    assert(!wins({7,8,9,20,20}));
    assert(!wins({27,28,29,32,32}));
    assert(!wins({0,0,0,0,0}));
    auto req=[](int seat, std::string op, Json::Value q=Json::objectValue){
        q["op"]=op; q["roomId"]="test"; q["requestId"]="id"; q["game"]="mahjong";
        return handleGameRoom(std::to_string(seat),q,[]{return "test";});
    };
    req(0,"create");
    for(int i=1;i<4;i++) req(i,"join");
    assert(req(4,"join").reply["error"]=="full");
    for(int i=0;i<3;i++) req(i,"ready");
    auto deal=req(3,"ready");
    assert(deal.update.isNull() && deal.recipients.empty() && deal.personalUpdates.size()==4);
    for(int i=0;i<4;i++){
        auto r=deal.personalUpdates.at(std::to_string(i))["room"];
        auto s=r["state"];
        assert(r==req(i,"sync").reply["room"] || s["hand"]==req(i,"sync").reply["room"]["state"]["hand"]);
        assert(s["hand"].size()==(i==0?14:13) && s["remaining"]==83);
        assert(!s.isMember("wall") && !s.isMember("hands") && !s.isMember("reveal"));
    }
    assert(!req(4,"summary").reply["room"].isMember("state"));
    assert(req(4,"sync").reply["error"]=="not_member");
    Json::Value q;
    q["revision"]=deal.reply["room"]["revision"];
    q["action"]["kind"]="discard";
    q["action"]["tile"]=req(0,"sync").reply["room"]["state"]["hand"][0];
    assert(req(1,"action",q).reply["error"]=="invalid");
    assert(req(0,"action",q).personalUpdates.size()==4);
    assert(req(0,"action",q).reply["error"]=="stale");
    assert(req(0,"undoRequest",q).reply["error"]=="phase");
    assert(req(2,"leave").personalUpdates.at("0")["room"]["phase"]=="closed");
    for(int game=0;game<80;++game) {
        Table t;
        t.start();
        for(int n=0;!t.finished();++n) {
            assert(n<600);
            const int seat=t.actor();
            auto v=t.view(seat);
            const auto& opts=v["options"];
            assert(t.view((seat+1)%4)["options"].empty());
            if (game%2 && opts.size()) assert(t.play(seat,opts[0]));
            else t.timeout();
        }
        auto fin=t.view(0);
        std::array<int,34> counts{};
        for(auto k:{"reveal","rivers"})
            for(auto& row:fin[k]) for(auto& x:row) counts.at(x.asInt())++;
        for(auto& row:fin["melds"]) for(auto& m:row) {
            int x=m["tile"].asInt();
            if(m["kind"]=="chi") for(int j=0;j<3;j++) counts.at(x+j)++;
            else counts.at(x)+=m["kind"]=="peng"?3:4;
        }
        int total=fin["remaining"].asInt();
        for(int c:counts){assert(c<=4);total+=c;}
        assert(total==136);
    }
    std::cout<<"Mahjong rules, room privacy, stale actions and 80 complete rounds passed\n";
}
CPP
"$tmp/test"
