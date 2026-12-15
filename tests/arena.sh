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
#include <thread>
#include <chrono>
#include <iostream>
#include <cmath>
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
    {
        Match mirror(2,2,1);
        run(mirror,countdown);
        run(mirror,34,Skill,Skill);
        auto pair=mirror.view()["fighters"];
        assert(pair[0]["pose"]==Stunned && pair[1]["pose"]==Stunned);
        assert(pair[0]["x"]==448 && pair[1]["x"]==552);
    }
    // The pull arrives after 16 travel ticks. A light hit preserves the stun
    // and leaves just enough time for a doubled ground smash in either seat.
    for (int seat : {0,1}) {
        Match m(2,2,1);
        auto use=[&](int n,int key){ run(m,n,seat?0:key,seat?key:0); };
        run(m,countdown);
        use(18,Skill);
        assert(m.view()["fighters"][1-seat]["pose"]==Pulled);
        run(m,16);
        auto victim=m.view()["fighters"][1-seat];
        assert(victim["pose"]==Stunned && victim["lock"]==60 && victim["age"]==0);
        run(m,4);
        use(24,Strike);
        use(16,Alt);
        victim=m.view()["fighters"][1-seat];
        assert(victim["hp"]==295-64 && victim["damage"]==44);
        run(m,16);
        assert(m.view()["fighters"][1-seat]["resist"]==60);
    }
    for (int guard : {0,int(LegacyGuard)}) {
        Match m(2,0,1);
        run(m,countdown);
        run(m,25,Right,Left);
        run(m,1,Jump);run(m,13);
        run(m,1,Alt);
        const auto height=m.view()["fighters"][0]["y"];
        run(m,24,0,guard);
        const auto pair=m.view()["fighters"];
        assert(pair[0]["pose"]==Volley && pair[0]["y"]==height);
        assert(pair[1]["pose"]==Launched && pair[1]["hp"]==(guard?261:241));
    }
    // A delayed edge must regenerate the same hook travel and route on rollback.
    {
        Timeline a(2,1,17), b(2,1,17);
        for (int i=0;i<countdown;++i) {a.step();b.step();}
        assert(a.input(0,Skill,1,countdown));
        for (int i=0;i<6;++i) {a.step();b.step();}
        assert(b.input(0,Skill,1,countdown));
        for (int i=0;i<49;++i) {
            a.step();b.step();
            assert(a.view()["crag"]==b.view()["crag"]);
            assert(a.view()["fighters"]==b.view()["fighters"]);
        }
    }
    // Move the opponent to the outer edge, then one step outside it.
    for (int seat : {0,1}) for (int extra : {0,1}) {
        Match m(seat?0:2,seat?2:0,17);
        run(m,countdown);
        run(m,52,seat?Right:0,seat?0:Left);
        run(m,extra,seat?Left:0,seat?0:Right);
        const auto pair=m.view()["fighters"];
        assert(pair[1]["x"].asInt()-pair[0]["x"].asInt()==210+extra);
        run(m,10,seat?0:Strike,seat?Strike:0);
        assert(m.view()["fighters"][1-seat]["hp"]==(extra?265:253));
    }
    {
        Match m(2,0,17,HammerKit::Original);
        run(m,countdown);
        run(m,58,0,Left); // 180, out of range under the previous rules
        run(m,10,Strike);
        assert(m.view()["fighters"][1]["hp"]==265);
    }
    for (int key : {Jump|Strike,Up|Strike,Low|Strike}) for (int extra : {0,1}) {
        Match m(2,0,17);
        run(m,countdown);
        run(m,59,0,Left);
        // The jump moves another eight units before its first active tick.
        run(m,4+extra+((key & Jump)?8:0),0,Right);
        run(m,1,key);
        run(m,(key & Jump)?2:6);
        const int damage=key & Jump ? 14 : key & Up ? 16 : 13;
        assert(m.view()["fighters"][1]["hp"]==265-(extra?0:damage));
    }
    // Lock the ruleset at room start, including compact broadcasts.
    for (int enabled : {0,1,2}) {
        const std::string room="crag"+std::to_string(enabled);
        auto send=[&](const std::string& who,const std::string& op,int flag){
            Json::Value q;
            q["game"]="arena";q["roomId"]=room;q["requestId"]="hammer";q["op"]=op;
            if(flag==2)q["arenaHammerRange"]=1;
            q["arenaHammers"]=flag?1:0;q["fighter"]=2;q["arenaStream"]=1;q["rollback"]=1;
            return handleGameRoom(who,q,[&]{return room;});
        };
        send(room+"a","create",2);send(room+"b","join",enabled);
        send(room+"a","ready",2);
        auto start=send(room+"b","ready",enabled);
        assert(start.startArena==room);
        assert(start.reply["room"]["state"].isMember("crag")==bool(enabled));
        std::this_thread::sleep_for(std::chrono::milliseconds(48));
        const auto state=advanceArena(room).update["state"];
        assert(state.isMember("fightersV1") && state.isMember("crag")==bool(enabled));
        if(enabled)assert(state["crag"][1].size()==(enabled==2?5u:4u) && state["strikes"].size()==7);
        if(enabled==2)assert(state["crag"][1][4]==210);
    }
    // Frost branches consume one roll per string, regardless of seat.
    for (int seat : {0,1}) for (int seed : {1,8192,12345}) {
        const int route=seed==1?1:seed==8192?2:3;
        Match m(1,1,seed);
        run(m,countdown);
        run(m,38,Right,Left);
        run(m,55,seat?0:Strike,seat?Strike:0);
        auto v=m.view();
        assert(v["ice"][seat][0]==route && v["strikes"][1+seat*3]==4);
        assert(v["fighters"][1-seat]["hp"]==235);
        assert(v["fighters"][1-seat]["pose"]==(route==1?Reeling:route==2?Knocked:Rooted));
    }
    {
        Match m(1,0,1);
        run(m,countdown);
        run(m,1,Skill);
        run(m,45);
        auto out=m.view();
        assert(out["fighters"][1]["hp"]==247 && out["ice"][1][6]==0);
        for(int i=0;i<65 && !m.view()["ice"][1][6].asInt();++i)run(m,1);
        assert(m.view()["ice"][1][6]==90 && m.view()["fighters"][1]["hp"]==247);
        run(m,90,0,Left);
        auto v=m.view();
        assert(v["ice"][1][6]==0 && v["fighters"][1]["x"]==645 && v["fighters"][0]["orb"]==-1);
    }
    {
        Match m(1,0,1);
        run(m,countdown);
        run(m,1,Low|Skill);
        run(m,128,Skill);
        auto v=m.view();
        assert(v["fighters"][1]["hp"]==249 && v["ice"][1][6]==0);
        assert(v["fighters"][0]["cool"]==52 && v["fighters"][0]["orb"]==-1);
        assert(v["ice"][0][3]==5);
    }
    for(bool marked : {false,true}) {
        Match m(1,0,1);
        run(m,countdown);
        for(int i=0;i<250 && m.view()["fighters"][0]["rage"]!=100;++i) {
            const auto pair=m.view()["fighters"];
            run(m,1,pair[1]["x"].asInt()-pair[0]["x"].asInt()>95?Right:Strike);
        }
        run(m,40);
        assert(m.view()["fighters"][0]["canUlt"].asBool());
        if(marked) {
            run(m,1,Skill);
            for(int i=0;i<110 && !m.view()["ice"][1][6].asInt();++i)run(m,1);
            assert(m.view()["ice"][1][6]==90);
        }
        const int hp=m.view()["fighters"][1]["hp"].asInt();
        run(m,1,Ultimate);
        run(m,9);
        auto start=m.view();
        assert(start["ice"][0][8]==120 && start["ice"][1][7]==1);
        assert(start["fighters"][1]["pose"]==(marked?Frozen:Idle));
        run(m,120);
        auto end=m.view();
        assert(end["fighters"][1]["hp"]==hp-40 && end["fighters"][1]["pose"]==Idle);
        assert(end["ice"][1][7]==0 && end["ice"][0][8]==0);
    }
    for (int seed : {1,12345}) for (int seat : {0,1}) {
        Match chain(0,0,seed);
        const int sign=seed==1?1:-1;
        run(chain,countdown);
        run(chain,38,Right,Left);
        auto strike=[&](int n){run(chain,n,seat?0:Strike,seat?Strike:0);};
        const int damage[]={9,10,12,20};
        for (int n=0;n<4;++n) {
            strike(n==0?4:n==3?19:16);
            auto s=chain.view();
            assert(s["strikes"][1+3*seat]==sign*(n+1));
            assert(s["strikes"][3+3*(1-seat)]==sign*(n+1));
            assert(s["fighters"][1-seat]["damage"]==damage[n]);
            assert(s["fighters"][seat]["rage"]==20*(n+1));
            if (n==3) {
                assert(s["fighters"][1-seat]["pose"]==(sign>0?Reeling:Knocked));
                assert(s["fighters"][1-seat]["hp"]==214);
            }
        }
        run(chain,35);
        assert(chain.view()["fighters"][1-seat]["pose"]==Idle);
    }
    // Rewind through the fourth contact: a late guard removes its damage
    // bonus and knockdown without consuming another random draw.
    Timeline earlyGuard(0,1,12345),lateGuard(0,1,12345);
    for(auto* t : {&earlyGuard,&lateGuard}){
        for(int i=0;i<countdown;++i)t->step();
        for(int i=0;i<38;i++){
            t->input(0,Right,i+1,t->ticks());t->input(1,Left,i+1,t->ticks());t->step();
        }
        t->input(1,0,39,t->ticks());
        for(int i=0;i<52;i++){t->input(0,Strike,39+i,t->ticks());t->step();}
        int at=t->ticks();
        if(t==&earlyGuard)assert(t->input(1,Right,40,at));
        for(int i=0;i<6;i++)t->step();
        if(t==&lateGuard){
            assert(t->view()["fighters"][1]["pose"]==Knocked);
            assert(t->input(1,Right,40,at));
        }
        auto v=t->view();
        assert(v["fighters"][1]["pose"]==Block && v["fighters"][1]["hp"]==247);
        assert(v["fighters"][0]["rage"]==60 && v["strikes"][6]==0);
    }
    assert(earlyGuard.view(true)==lateGuard.view(true));
    for (int seat : {0,1}) {
        Match duel(0,0);
        auto play = [&](int n, int k=0){ run(duel,n,seat?0:k,seat?k:0); };
        auto player = [&]{return duel.view()["fighters"][seat];};
        auto enemy = [&]{return duel.view()["fighters"][1-seat];};
        const int forward = seat ? Left : Right, back = seat ? Right : Left;
        play(countdown);
        play(76,forward);
        play(1,Up|Skill);
        play(12);
        assert(player()["pose"]==Dragon && enemy()["pose"]==Lifted);
        assert(enemy()["y"].asInt()==player()["y"].asInt()+28);
        play(28);
        assert(enemy()["y"]==0 && player()["y"]==0 && enemy()["hp"]==239);
        for(int i=0;i<240 && player()["rage"]!=100;i++)
            play(1,std::abs(player()["x"].asInt()-enemy()["x"].asInt())>100?forward:Strike);
        play(18);
        play(3,back);
        play(1,forward|Alt);
        assert(player()["pose"]==Wheel);
        for(int i=0;i<25 && enemy()["pose"]!=Trapped;i++) play(1);
        assert(enemy()["pose"]==Trapped && player()["canUlt"].asBool());
        Match timed=duel;
        const int hp=enemy()["hp"].asInt();
        run(timed,90);
        assert(timed.view()["fighters"][1-seat]["hp"]==hp-15);
        assert(timed.view()["fighters"][1-seat]["pose"]==Idle);
        play(89);
        play(1,Ultimate);
        assert(player()["pose"]==Eclipse && player()["rage"]==0 && enemy()["pose"]==Sealed);
        play(36);
        assert(enemy()["hp"]==hp-15);
        play(1);
        assert(enemy()["hp"]==hp-95);
        play(85);
        assert(enemy()["hp"]==hp-95 && enemy()["pose"]==Idle);
    }
    // A delayed turn + throw replays the original retreat, including a tap
    // released in the same simulation tick. No new wire key is necessary.
    Timeline direct(0,1,17),late(0,1,17);
    for(auto* t : {&direct,&late}){
        for(int i=0;i<countdown;++i)t->step();
        assert(t->input(0,Left,1,countdown));
        t->step();
        assert(t->view(true)["replay"]["blaze"][0].asInt()>countdown);
        if(t==&late)for(int i=0;i<7;++i)t->step();
        assert(t->input(0,Right|Alt,2,countdown+1));
        assert(t->input(0,0,3,countdown+1));
        if(t==&direct)for(int i=0;i<7;++i)t->step();
        assert(t->view()["fighters"][0]["pose"]==Wheel);
        for(int i=0;i<50;++i)t->step();
        assert(t->view()["fighters"][1]["pose"]==Trapped);
    }
    assert(direct.view(true)==late.view(true));
    Match m(0,1);
    run(m,countdown,Strike,Skill);
    assert(m.view()["fighters"][0]["hp"]==265);
    run(m,40,Right,Left);
    m.input(0,Jump|Strike); m.input(0,0);
    run(m,4);
    assert(m.view()["fighters"][0]["pose"]==Kick);
    assert(m.view()["fighters"][1]["hp"]==266);
    run(m,35);
    // Holding only the relative back direction defends, on either side.
    Match retreat(0,1);
    run(retreat,countdown);
    run(retreat,10,Left,Right);
    auto backs=retreat.view()["fighters"];
    assert(backs[0]["pose"]==Block && backs[0]["x"]==255);
    assert(backs[1]["pose"]==Block && backs[1]["x"]==745);
    run(retreat,1,Left|Strike,Right|Jump);
    assert(retreat.view()["fighters"][0]["pose"]==Punch);
    assert(retreat.view()["fighters"][1]["pose"]==Air);
    run(retreat,2,0,Right);
    assert(retreat.view()["fighters"][1]["pose"]==Air);

    // Trap the defender at the edge. Four blocked punches trigger exactly
    // 30 simulation ticks of vulnerability, even under continuous input.
    Match corner(0,0,1);
    run(corner,countdown); run(corner,160,Right,Right);
    for (int count=1;count<=4;++count) {
        if (count==4) {
            Match released=corner;
            run(released,19,Strike);
            auto v=released.view();
            assert(v["fighters"][1]["pose"]==Reeling && v["fighters"][1]["damage"]==20);
            assert(v["fighters"][0]["rage"]==20 && v["fighters"][0]["fatigue"]==0);
        }
        run(corner,count==1?4:count==4?19:16,Strike,Right);
        auto v=corner.view();
        assert(v["strikes"][1]==count && v["strikes"][6]==0);
        auto p=v["fighters"];
        assert(p[1]["blocked"].asBool() && p[1]["pose"]==Block);
        assert(p[1]["hp"]==265-2*count && p[0]["rage"]==0);
        assert(p[0]["pressure"]==count%4);
        assert(p[0]["fatigue"]==(count==4?30:0));
    }
    assert(corner.view()["fighters"][0]["pose"]==Punch);
    run(corner,4,Left|Jump|Skill|Strike,Strike);
    assert(corner.view()["fighters"][0]["hp"]==256);
    run(corner,25,Strike);
    auto tired=corner.view()["fighters"][0];
    assert(tired["fatigue"]==1 && tired["pose"]==Tired && tired["y"]==0);
    run(corner,1,Strike);
    assert(corner.view()["fighters"][0]["pose"]==Punch);

    Match breaks(0,0);
    run(breaks,countdown);run(breaks,160,Right,Right);
    run(breaks,6,Up|Strike,Right);
    auto def=breaks.view()["fighters"];
    assert(def[0]["pressure"]==1 && def[1]["hp"]==263 && def[1]["y"]==0);
    run(breaks,pressureWindow,0,Right);
    assert(breaks.view()["fighters"][0]["pressure"]==0);
    run(breaks,5,Strike,Right);
    assert(breaks.view()["fighters"][0]["pressure"]==1);
    run(breaks,16,Strike);
    assert(breaks.view()["fighters"][0]["pressure"]==0);
    assert(breaks.view()["fighters"][0]["rage"]==20);
    Match orb(1,0);
    run(orb,countdown);run(orb,65,Skill,Right);
    assert(orb.view()["fighters"][1]["damage"]==3);
    assert(orb.view()["fighters"][0]["pressure"]==1);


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
        run(battle,160,Right,Right);
        run(battle,24,Strike,Right);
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
        assert(battle.view()["fighters"][0]["pose"]==(id==2 ? Orbit : Burst));
        run(battle,id==2 ? 120 : 30);
        run(battle,1,Low|Skill);
        assert(battle.view()["fighters"][0]["pose"]==Secret);
        auto p=battle.view()["fighters"][0];
        assert(p["altCool"].asInt()>0 && p["cool"].asInt()>0 && p["secretCool"]==p["cool"]);
    }
    // A direction change cannot spend the same button twice, even on the
    // penultimate tick. The other button remains available throughout.
    for (int id=0; id<fighterCount; ++id) {
        for (bool secretFirst : {false,true}) {
            Match cd(id,1);
            run(cd,countdown);
            run(cd,1,secretFirst ? Low|Skill : Skill);
            const int duration=cd.view()["fighters"][0]["cool"].asInt();
            assert(duration>80);
            run(cd,40);
            run(cd,1,secretFirst ? Skill : Low|Skill);
            auto p=cd.view()["fighters"][0];
            assert(p["pose"]==Idle && p["cool"]==duration-41 && p["secretCool"]==p["cool"]);
            run(cd,1,Alt);
            assert(cd.view()["fighters"][0]["pose"]==Burst);
            run(cd,duration-43);
            assert(cd.view()["fighters"][0]["cool"]==1);
            run(cd,1,secretFirst ? Skill : Low|Skill);
            auto ready=cd.view()["fighters"][0];
            assert(ready["pose"]==(secretFirst?Special:Secret) && ready["cool"]==duration);
        }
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
    // A block arriving after impact must produce precisely the same state
    // as an on-time block, including a tap/release and the other seat's inputs.
    Timeline prompt(0,1,18), delayed(0,1,18);
    for (auto* game : {&prompt,&delayed}) {
        for (int i=0;i<countdown;++i) game->step();
        for (int i=0;i<39;++i) {
            game->input(0,Right,i+1,game->ticks());
            game->input(1,Left,i+1,game->ticks());
            game->step();
        }
    }
    const int impact=prompt.ticks();
    for(auto* game:{&prompt,&delayed}){
        assert(game->input(0,Strike,40,impact));
        assert(game->input(0,0,41,impact));
        assert(game->input(1,0,40,impact));
        if(game==&prompt)assert(game->input(1,Right,41,impact));
        for(int n=0;n<7;n++)game->step();
    }
    assert(delayed.view()["fighters"][1]["hp"].asInt()<prompt.view()["fighters"][1]["hp"].asInt());
    assert(delayed.input(1,Right,41,impact));
    assert(delayed.view(true)==prompt.view(true));
    assert(!delayed.input(1,Strike,41,impact));
    assert(delayed.view()["fighters"][1]["blocked"].asBool());
    for(int i=0;i<24;++i)delayed.step();
    assert(delayed.input(1,0,42,0));
    assert(delayed.view()["fighters"][1]["lastInput"].asInt()==delayed.ticks()-Timeline::window);
    assert(delayed.input(1,0,43,2000000));
    assert(delayed.view()["fighters"][1]["lastInput"].asInt()==delayed.ticks());
    Match tank(2,4);
    run(tank,endTick);
    assert(tank.view()["roundWinner"]==-1);

    auto req=[](std::string user,std::string op,int id=0){
        Json::Value q;
        q["requestId"]="test";q["op"]=op;q["game"]="arena";q["roomId"]="arena";
        if (op=="fighter") q["fighter"]=id;
        return handleGameRoom(user,q,[]{return "arena";});
    };
    req("a","create");
    assert(req("a","fighter",7).reply["error"]=="invalid");
    req("a","fighter",6);
    const auto firstDeadline=req("b","join").pickDeadline;
    assert(req("c","join").reply["error"]=="full");
    assert(req("a","ready").startArena.empty());
    assert(req("a","fighter").reply["error"]=="phase");
    auto start=req("b","ready");
    assert(start.startArena=="arena");
    assert(finishArenaPick("arena",firstDeadline,firstDeadline).startArena.empty());
    assert(start.reply["room"]["state"]["fighters"][0]["id"]==6);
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
    assert(frame.arenaActive && frame.nextArenaTick.time_since_epoch().count()>0);
    std::this_thread::sleep_until(frame.nextArenaTick+std::chrono::milliseconds(2));
    auto following=advanceArena("arena");
    assert(following.nextArenaTick>frame.nextArenaTick);
    auto gap=std::chrono::duration_cast<std::chrono::microseconds>(following.nextArenaTick-frame.nextArenaTick).count();
    assert(std::abs(gap*rate-std::llround(gap*rate/1e6)*1000000)<rate);

    input["seq"] = -1;
    assert(!arenaInput("b",input));
    input["seq"] = 12;
    input["keys"] = Left;
    assert(arenaInput("b",input));
    Json::Value hello;
    hello["op"]="sync";hello["requestId"]="s";hello["roomId"]="arena";
    hello["arenaStream"]=1;
    const auto nextFrame=[]{
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        auto update=advanceArena("arena");
        assert(update.arenaActive && update.recipients.size()==2);
        return update.update;
    };
    handleGameRoom("a", hello, []{return "unused";});
    auto mixed=nextFrame();
    assert(!mixed["state"].isMember("fightersV1"));
    assert(mixed["state"]["fighters"][1]["ack"]==12);
    assert(mixed["state"]["fighters"][1]["held"]==Left);
    assert(mixed["state"]["fighters"][0]["ack"]==0);
    handleGameRoom("b", hello, []{return "unused";});
    auto stream=nextFrame();
    assert(stream["serverMs"].isNumeric() && stream["serverMs"].asDouble()>=0);
    assert(stream["readyUs"]>mixed["readyUs"] && stream["simUs"].isInt() && stream["lockUs"].isInt());
    auto pair=stream["state"]["fightersV1"];
    if(pair[0][0]==0 || pair[1][0]==0)assert(stream["state"]["strikes"].size()==7);
    if(pair[0][0]==1 || pair[1][0]==1)assert(stream["state"]["ice"][0].size()==11);
    assert(pair.size()==2 && !stream["state"].isMember("fighters"));
    assert(pair[1].size()==32 && pair[1][25]==12 && pair[1][26]==Left);
    auto snapshot=handleGameRoom("a",hello,[]{return "unused";}).reply["room"]["state"];
    assert(snapshot["tick"]==stream["state"]["tick"]);
    assert(snapshot["fighters"][1]["x"]==pair[1][1]);
    assert(snapshot["fighters"][0]["hp"]==pair[0][4]);
    Json::StreamWriterBuilder writer;
    writer["indentation"]="";
    const auto packedSize=Json::writeString(writer,stream).size();
    const auto fullSize=Json::writeString(writer,mixed).size();
    assert(packedSize*2 < fullSize);
    std::cout<<"Arena compact JSON bytes: "<<packedSize<<" vs "<<fullSize<<std::endl;
    hello["rollback"]=1;
    handleGameRoom("a",hello,[]{return "unused";});
    assert(!nextFrame()["state"].isMember("replay"));
    handleGameRoom("b",hello,[]{return "unused";});
    assert(nextFrame()["state"]["replay"]["extra"].size()==6);
    assert(canUseGameRelay("a", "arena") && canUseGameRelay("b", "arena"));
    assert(!canUseGameRelay("c", "arena") && !canUseGameRelay("a", "other"));
    input["at"]=handleGameRoom("b",hello,[]{return "unused";}).reply["room"]["state"]["tick"];
    input["seq"]=14;
    assert(!arenaInput("b",input,true)); // no jumping over a missing press
    input["seq"]=13;
    assert(arenaInput("b",input,true));
    input["udpCopy"]=true;
    assert(!arenaInput("b",input)); // delayed reliable copy
    input["seq"]=14;
    assert(arenaInput("b",input));
    assert(!arenaInput("b",input,true)); // delayed fast copy
    Json::Value signal;
    signal["roomId"]="arena";signal["kind"]="offer";signal["data"]="{}";
    signal["to"]="c";
    assert(gameSignal("c", signal).recipients.empty());
    assert(gameSignal("b", signal).recipients.empty());
    auto routed=gameSignal("a",signal);
    assert(routed.recipients.size()==1&&routed.recipients.count("b"));
    assert(routed.update["from"]==0&&!routed.update.isMember("to"));
    signal["data"]=std::string(13000,'x');
    assert(gameSignal("a",signal).recipients.empty());
    signal["kind"]="lease";signal["data"]="on";
    for(auto u:{"a","b"})assert(gameSignal(u,signal).recipients.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(22));
    auto checkpoint=advanceArena("arena");
    assert(checkpoint.arenaActive&&checkpoint.recipients.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    assert(advanceArena("arena").recipients.size()==2);
    signal["data"]="off";
    gameSignal("a",signal);
    nextFrame();
    // Rejoining with a legacy client restores full object broadcasts.
    req("b","sync");
    assert(nextFrame()["state"]["fighters"].size()==2);
    auto closed=req("b","leave");
    assert(closed.update["room"]["state"]["winnerSeat"]==0);
    assert(!canUseGameRelay("a","arena"));
    signal["kind"]="hello";assert(gameSignal("b",signal).recipients.empty());
    assert(advanceArena("arena").recipients.empty() && !arenaInput("b",input));
    using namespace std::chrono;
    auto pick=[](const char* user,const char* op,int hero=-1){
        Json::Value q;
        q["requestId"]="select";q["op"]=op;q["game"]="arena";q["roomId"]="pick";
        q["arenaStream"]=1;q["rollback"]=1;
        if(hero>=0)q["fighter"]=hero;
        return handleGameRoom(user,q,[]{return "pick";});
    };
    assert(!pick("host","create").reply["room"].isMember("pickRemainingMs"));
    pick("host","fighter",2);
    auto full=pick("guest","join");
    auto due=full.pickDeadline;
    assert(full.reply["room"]["pickRemainingMs"].asInt()>59000);
    assert(full.reply["room"]["players"][1]["fighter"]==3);
    assert(pick("guest","join").pickDeadline==steady_clock::time_point{});
    auto preview=pick("guest","fighter",5);
    assert(preview.recipients.count("host") && preview.update["room"]["players"][1]["fighter"]==5);
    assert(!pick("stranger","summary").reply["room"].isMember("players"));
    auto vacant=pick("guest","leave");
    assert(!vacant.update["room"].isMember("pickRemainingMs"));
    assert(vacant.update["room"]["players"][0]["fighter"]==2);
    assert(finishArenaPick("pick",due,due).startArena.empty());
    auto next=pick("replacement","join").pickDeadline;
    assert(next>due && finishArenaPick("pick",due,next).startArena.empty());
    assert(finishArenaPick("pick",next,next-milliseconds(1)).pickDeadline==next);
    assert(pick("host","ready",7).reply["error"]=="invalid");
    assert(pick("host","ready",4).update["room"]["players"][0]["fighter"]==4);
    assert(pick("host","fighter",6).reply["error"]=="phase");
    assert(pick("host","ready",1).reply["room"]["players"][0]["fighter"]==4);
    pick("replacement","sync");
    pick("replacement","fighter",4);
    const auto timeout=finishArenaPick("pick",next,next);
    const auto& started=timeout.update["room"];
    assert(timeout.startArena=="pick" && timeout.recipients.size()==2);
    assert(started["phase"]=="playing" && !started.isMember("pickRemainingMs"));
    assert(started["state"].isMember("replay"));
    for(int seat=0;seat<2;++seat){
        assert(started["players"][seat]["ready"]==true);
        assert(started["state"]["fighters"][seat]["id"]==4);
    }
    assert(pick("replacement","ready",6).reply["error"]=="phase");
    assert(finishArenaPick("pick",next,next+seconds(1)).startArena.empty());
    std::cout<<"Arena combat, timing, arbitration and room checks passed\n";
}
CPP
"$tmp/test"
