#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
 Arena.cpp Mahjong.cpp GameRoomService.cpp XiangqiRules.cpp -x c++ - -ljsoncpp -o "$tmp/test" <<'CPP'
#include "GameRoomService.h"
#include "Arena.h"
#include <cassert>
#include <iostream>
using namespace arena;
void run(Match& m, int n, int a=0, int b=0) {
    while (n--) {m.input(0,a); m.input(1,b); m.step();}
}
int main(){
    Match m(0,1);
    run(m,countdown,Strike,Skill);
    assert(m.view()["fighters"][0]["hp"]==100);
    run(m,22,Right,Left);
    m.input(0,Jump|Strike); m.input(0,0);
    run(m,4);
    assert(m.view()["fighters"][0]["pose"]==Kick);
    assert(m.view()["fighters"][1]["hp"]==86);
    run(m,35);
    run(m,200,Right|Strike,Guard);
    assert(m.view()["fighters"][1]["hp"]==86);
    for(int i=0; i<400 && !m.over(); ++i){
        auto p=m.view()["fighters"];
        run(m,1,(p[0]["x"].asInt()<p[1]["x"].asInt()?Right:Left)|Strike);
    }
    assert(m.view()["winnerSeat"]==0);
    auto final=m.view();
    run(m,12,Strike,Strike);
    assert(m.view()==final);

    Match skills(0,1);
    run(skills,countdown);
    run(skills,26,0,Skill);
    assert(skills.view()["fighters"][0]["hp"]==82);
    run(skills,32,Right,0);
    run(skills,15,Skill,0);
    assert(skills.view()["fighters"][1]["hp"]==78);
    run(skills,2000);
    assert(skills.view()["winnerSeat"]==0);

    Match draw(0,1);
    run(draw,countdown);
    draw.input(0,Right);
    for(int i=0;i<60;++i)draw.step();
    assert(draw.view()["fighters"][0]["pose"]==Idle);
    run(draw,2000);
    assert(draw.view()["winnerSeat"]==-1);
    Match trade(0,1);
    run(trade,countdown);
    run(trade,1100,Right|Strike,Left|Strike);
    assert(trade.view()["fighters"][0]["hp"]==0);
    assert(trade.view()["winnerSeat"]==-1);

    auto req=[](std::string user,std::string op,int id=0){
        Json::Value q;
        q["requestId"]="test";q["op"]=op;q["game"]="arena";q["roomId"]="arena";
        q["fighter"]=id;
        return handleGameRoom(user,q,[]{return "arena";});
    };
    req("a","create");
    assert(req("a","fighter",3).reply["error"]=="invalid");
    req("a","fighter",1);
    req("b","join");
    assert(req("c","join").reply["error"]=="full");
    assert(req("a","ready").startArena.empty());
    assert(req("a","fighter").reply["error"]=="phase");
    auto start=req("b","ready");
    assert(start.startArena=="arena");
    assert(start.reply["room"]["state"]["fighters"][1]["id"]==0);
    assert(req("a","action").reply["error"]=="phase");
    assert(req("a","undoRequest").reply["error"]=="phase");
    Json::Value input;
    input["roomId"]="arena";input["keys"]=256;
    assert(!arenaInput("a",input));
    input["keys"]=Skill;
    assert(!arenaInput("c",input));
    assert(arenaInput("b",input));
    auto frame=advanceArena("arena");
    assert(frame.recipients.size()==2 && frame.update["type"]=="arenaFrame");
    for(auto user: {"a","b"}) {
        auto synced=req(user,"sync").reply["room"]["state"];
        synced.removeMember("elapsedMs");
        assert(synced==frame.update["state"]);
    }
    auto closed=req("b","leave");
    assert(closed.update["room"]["state"]["winnerSeat"]==0);
    assert(advanceArena("arena").recipients.empty() && !arenaInput("b",input));
    std::cout<<"Arena combat, timing, arbitration and room checks passed\n";
}
CPP
"$tmp/test"
