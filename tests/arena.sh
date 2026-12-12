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
void winRound(Match& m, int seat) {
    run(m, countdown);
    for (int i=0; i<700 && m.view()["roundWinner"]==-2; ++i) {
        auto p=m.view()["fighters"];
        int dx=(p[1-seat]["x"].asInt()-p[seat]["x"].asInt());
        int k=std::abs(dx)>100 ? (dx>0?Right:Left) : Strike;
        run(m,1,seat?0:k,seat?k:0);
    }
    assert(m.view()["roundWinner"]==seat);
}

int main(){
    Match m(0,1);
    run(m,countdown,Strike,Skill);
    assert(m.view()["fighters"][0]["hp"]==265);
    run(m,40,Right,Left);
    m.input(0,Jump|Strike); m.input(0,0);
    run(m,4);
    assert(m.view()["fighters"][0]["pose"]==Kick);
    assert(m.view()["fighters"][1]["hp"]==266);
    run(m,35);
    run(m,200,Right|Strike,Guard);
    assert(m.view()["fighters"][1]["hp"]==266);

    Match commands(0,1);
    run(commands,countdown);
    run(commands,39,Right,Left);
    run(commands,1,Up);
    assert(commands.view()["fighters"][0]["y"]==0);
    commands.input(0,Up|Strike);commands.input(0,0);
    run(commands,6);
    assert(commands.view()["fighters"][0]["pose"]==Rising);
    assert(commands.view()["fighters"][1]["hp"]==264);
    assert(commands.view()["fighters"][1]["y"].asInt()>0);
    assert(commands.view()["fighters"][1]["pose"]==Launched);
    assert(commands.view()["fighters"][0]["rage"]==0);
    run(commands,22);run(commands,10,Right);
    run(commands,1,Low|Strike);
    run(commands,10);
    assert(commands.view()["fighters"][0]["pose"]==Sweep);
    assert(commands.view()["fighters"][1]["hp"]==251);

    Match skills(0,1);
    run(skills,countdown);
    run(skills,48,0,Skill);
    assert(skills.view()["fighters"][0]["hp"]==247);
    run(skills,55,Right,0);
    run(skills,23,Skill,0);
    assert(skills.view()["fighters"][1]["hp"]==258);
    run(skills,endTick-skills.ticks());
    assert(skills.view()["roundWinner"]==0 && !skills.over());

    Match series(0,1);
    winRound(series,0);
    assert(!series.over() && series.view()["score"][0]==1);
    int t=series.ticks();
    run(series,intermission,Up|Strike,Skill);
    auto r=series.view();
    assert(series.ticks()==t+intermission && r["round"]==2 && r["roundTick"]==0);
    assert(r["fighters"][1]["hp"]==280 && r["fighters"][0]["cool"]==0);
    winRound(series,1);
    run(series,intermission);
    assert(series.view()["round"]==3 && !series.over());
    winRound(series,0);
    assert(series.view()["winnerSeat"]==0 && series.view()["score"][0]==2);
    auto final=series.view();
    run(series,12,Strike,Strike);
    assert(series.view()==final);
    Match straight(1,0);
    winRound(straight,1);run(straight,intermission);winRound(straight,1);
    assert(straight.view()["winnerSeat"]==1 && straight.view()["round"]==2);

    Match draw(0,1);
    run(draw,countdown);
    draw.input(0,Right);
    for(int i=0;i<60;++i)draw.step();
    assert(draw.view()["fighters"][0]["pose"]==Idle);
    run(draw,3*(endTick+intermission));
    assert(draw.view()["winnerSeat"]==-1);
    Match trade(0,0);
    run(trade,countdown);
    for(int i=0; i<1100 && trade.view()["roundWinner"]==-2;++i) {
        auto p=trade.view()["fighters"];
        bool close=p[1]["x"].asInt()-p[0]["x"].asInt()<=100;
        run(trade,1,close?Strike:Right,close?Strike:Left);
    }
    assert(trade.view()["fighters"][0]["hp"]==0);
    assert(trade.view()["roundWinner"]==-1 && !trade.over());
    run(trade,intermission);
    assert(trade.view()["round"]==1 && trade.view()["score"][1]==0);

    // Only successful, unguarded normals build meter. Keep walking into range.
    for (int id=0; id<fighterCount; ++id) {
        Match battle(id,0);
        run(battle,countdown);
        run(battle,1,Ultimate);
        assert(battle.view()["fighters"][0]["pose"]!=Finisher);
        run(battle,108,Right,Guard);
        run(battle,24,Strike,Guard);
        assert(battle.view()["fighters"][0]["rage"]==0);
        for (int i=0;i<240 && battle.view()["fighters"][0]["rage"]!=100;++i) {
            auto f=battle.view()["fighters"];
            run(battle,1,f[1]["x"].asInt()-f[0]["x"].asInt()>100?Right:Strike);
        }
        int before=battle.view()["fighters"][1]["hp"].asInt();
        auto ready=battle.view()["fighters"][0];
        assert(ready["rage"]==100 && ready["canUlt"].asBool());
        run(battle,1,Ultimate);
        auto spent=battle.view()["fighters"][0];
        assert(spent["rage"]==0 && spent["pose"]==Finisher && !spent["canUlt"].asBool());
        run(battle,45,Ultimate);
        auto after=battle.view()["fighters"];
        if (id==0 || id==1 || id==6) assert(after[1]["hp"].asInt()<before);
        else assert(after[0]["buffLeft"].asInt()>0);
        assert(after[0]["rage"]==0 && after[0]["pose"]!=Finisher);
        run(battle,1,Alt);
        assert(battle.view()["fighters"][0]["pose"]==Burst);
        run(battle,30);
        run(battle,1,Low|Skill);
        assert(battle.view()["fighters"][0]["pose"]==Secret);
        auto p=battle.view()["fighters"][0];
        assert(p["altCool"].asInt()>0 && p["secretCool"].asInt()>0 && p["cool"]==0);
    }
    Match stagger(0,0);
    run(stagger,countdown);run(stagger,41,Right,Left);
    run(stagger,6,Strike);run(stagger,13);
    assert(stagger.view()["fighters"][0]["rage"]==20);
    run(stagger,8,0,Alt);
    auto stunned=stagger.view()["fighters"];
    assert(stunned[0]["pose"]==Stunned && stunned[0]["rage"]==5 && stunned[1]["rage"]==0);
    run(stagger,14,Jump|Strike);
    assert(stagger.view()["fighters"][0]["pose"]==Stunned);
    run(stagger,18);
    assert(stagger.view()["fighters"][0]["resist"].asInt()>0);
    run(stagger,6,0,Up|Strike);
    assert(stagger.view()["fighters"][0]["pose"]!=Launched);
    Match tank(2,4);
    run(tank,endTick);
    assert(tank.view()["roundWinner"]==-1);

    auto req=[](std::string user,std::string op,int id=0){
        Json::Value q;
        q["requestId"]="test";q["op"]=op;q["game"]="arena";q["roomId"]="arena";
        q["fighter"]=id;
        return handleGameRoom(user,q,[]{return "arena";});
    };
    req("a","create");
    assert(req("a","fighter",7).reply["error"]=="invalid");
    req("a","fighter",6);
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
    input["roomId"]="arena";input["keys"]=1024;
    assert(!arenaInput("a",input));
    input["keys"]=Up|Low;
    assert(!arenaInput("a",input));
    input["keys"]=Alt|Ultimate;
    assert(arenaInput("a",input));
    input["keys"]=Low|Strike;
    assert(arenaInput("a",input));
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
