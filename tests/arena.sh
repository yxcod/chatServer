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
    // One isolated jab, then a fresh four-hit chain earns exactly 100 rage.
    // The fourth hit can be cancelled into a capture even after a launcher.
    for (int id : {9,10}) for (int seat : {0,1}) for (int modifier : {0,int(Up),int(Low)}) {
        Match m(seat ? 0 : id, seat ? id : 0, 581);
        auto press = [&](int frames,int key) { run(m,frames,seat?0:key,seat?key:0); };
        run(m,countdown);
        press(id==9?63:75,seat?Left:Right);
        press(5,Strike);
        run(m,40);
        press(id==9?52:59,Strike|modifier);
        run(m,10);
        auto frame=m.view()["fighters"];
        assert(frame[seat]["rage"]==100 && frame[seat]["canUlt"].asBool());
        const int hp=frame[1-seat]["hp"].asInt();
        press(1,Ultimate);
        frame=m.view()["fighters"];
        assert(frame[seat]["rage"]==0 && frame[seat]["pose"]==(id==9?Petals:Theatre));
        assert(frame[1-seat]["pose"]==(id==9?Suspended:Ensnared));
        run(m,145);
        frame=m.view()["fighters"];
        assert(frame[1-seat]["hp"]==hp-(id==9?90:80));
        assert(frame[seat]["y"]==0 && frame[1-seat]["y"]==0);
    }
    // Ling: play both seats from the normal spawn, without seeding cooldowns or rage.
    for (int seat : {0,1}) {
        Match m(seat?0:9,seat?9:0,581);
        const int forward=seat?Left:Right;
        auto press=[&](int n,int k){run(m,n,seat?0:k,seat?k:0);};
        run(m,countdown);
        press(23,forward);
        press(14,Skill);
        auto v=m.view();
        assert(v["ling"][1-seat][0]==88 && v["fighters"][seat]["cool"]==407);
        assert(v["fighters"][seat]["secretCool"]==407);
        run(m,16);
        v=m.view();
        assert(v["ling"][1-seat][0]==72 && v["fighters"][1-seat]["x"]==v["ling"][1-seat][1]);
        run(m,3);
        press(47,Alt);
        v=m.view();
        assert(v["ling"][seat][6]==7 && v["ling"][seat][3]==4);
        assert(v["fighters"][1-seat]["hp"]==215 && v["ling"][1-seat][0]==0);
        press(25,forward);press(72,Strike);run(m,35);
        press(10,forward);press(30,Strike);run(m,21);
        v=m.view();
        assert(v["fighters"][seat]["rage"]==100 && v["fighters"][1-seat]["hp"]==143);
        press(15,Ultimate);
        v=m.view();
        assert(v["fighters"][seat]["pose"]==Petals && v["fighters"][1-seat]["pose"]==Suspended);
        assert(v["ling"][seat][3]==0 && v["ling"][seat][5]==1);
        run(m,131);
        v=m.view();
        assert(v["fighters"][1-seat]["hp"]==53 && v["fighters"][1-seat]["pose"]==Knocked);
        assert(v["fighters"][seat]["y"]==0 && v["fighters"][1-seat]["y"]==0);
    }
    for (int seat : {0,1}) {
        Match m(seat?0:8,seat?8:0,581);
        run(m,countdown);
        auto press=[&](int n,int k){run(m,n,seat?0:k,seat?k:0);};
        auto check=[&](int wine,int drink,int lean){
            auto state=m.view();
            auto p=state["fighters"][seat];
            assert(state["shen"][seat][1]==wine && p["altCool"]==drink && p["secretCool"]==lean);
        };
        press(1,Alt);run(m,149);check(1,1,0);
        press(1,Alt);run(m,32);check(1,118,0);
        run(m,1);check(2,900,0);
        press(1,Low|Alt);check(2,899,150);
        assert(m.view()["fighters"][seat]["pose"]==Lean);
        run(m,148);press(1,Low|Alt);check(2,750,1);
        run(m,1);press(1,Low|Alt);check(2,748,150);
        run(m,747);check(0,1,0);
        press(1,Alt);check(0,150,0);
    }
    for (int seat : {0,1}) {
        for (bool blockFirst : {false,true}) {
            Match m(seat?0:8,seat?8:0,581);
            run(m,countdown);
            auto press=[&](int n,int key,int other=0){run(m,n,seat?other:key,seat?key:other);};
            press(1,Alt);press(36,0);
            press(1,Skill);press(6,0);
            auto state=m.view();
            assert(state["fighters"][seat]["pose"]==Special);
            assert(state["shen"][seat].size()==35);
            press(35,0,blockFirst?(seat?Left:Right):0);
            press(60,0);
            state=m.view();
            assert(state["shen"][seat].size()==11);
            assert(state["shen"][seat][9]==(blockFirst?14:15));
            assert(state["fighters"][1-seat]["hp"]==(blockFirst?243:225));
            assert(state["fighters"][1-seat]["damage"]==(blockFirst?7:19));
        }
        Match sober(seat?0:8,seat?8:0,581);
        run(sober,countdown);
        run(sober,1,seat?0:Skill,seat?Skill:0);
        assert(sober.view()["fighters"][seat]["pose"]==Ghost);
    }
    // Earn rage through five hits, retreat to the opening distance, drink twice.
    for (int seat : {0,1}) {
        Match m(seat?0:8,seat?8:0,581);
        run(m,countdown);
        auto press=[&](int n,int k){run(m,n,seat?0:k,seat?k:0);};
        const int forward=seat?Left:Right;
        press(62,forward);press(61,Strike);run(m,47);
        press(14,forward);press(7,Strike);run(m,22);
        press(180,seat?Right:Left);
        auto f=m.view()["fighters"];
        assert(f[seat]["rage"]==100 && f[1]["x"].asInt()-f[0]["x"].asInt()==470);
        press(1,Alt);run(m,150);press(1,Alt);run(m,36);
        assert(m.view()["shen"][seat][1]==2);
        press(1,Low);
        m.input(seat,Low|Ultimate);
        run(m,1); // release both controls before the next step
        assert(m.view()["fighters"][seat]["pose"]==Moon);
        run(m,19);
        assert(m.view()["fighters"][seat]["pose"]==Split);
        run(m,60);
        assert(m.view()["fighters"][1-seat]["hp"].asInt()==f[1-seat]["hp"].asInt()-73);
    }
    for (int seat : {0,1}) {
        Match m(seat?0:8,seat?8:0,581);
        run(m,countdown);
        auto press=[&](int n,int k){run(m,n,seat?0:k,seat?k:0);};
        press(34,Alt);
        assert(m.view()["shen"][seat][1]==1);
        press(120,0);press(34,Alt);
        assert(m.view()["shen"][seat][1]==2 && m.view()["shen"][seat][2]==300);
        run(m,37,Right,Left);
        press(17,Strike); press(1,Strike|(seat?Right:Left));press(45,Strike);
        auto state=m.view();
        assert(state["shen"][seat][0]==3 && state["fighters"][1-seat]["hp"]==208);
        assert(state["fighters"][0]["x"].asInt()>state["fighters"][1]["x"].asInt());
    }
    for (int seat : {0,1}) {
        for (int route : {1,2,3}) {
            Match m(seat?0:5,seat?5:0,333);
            run(m,countdown);
            run(m,48,Right,Left);
            auto press = [&](int n,int k){run(m,n,seat?0:k,seat?k:0);};
            press(55,Strike);
            press(2,0);
            press(route==3?37:1,route==2?Strike|(seat?Right:Left):Strike);
            press(10,0);
            const auto s=m.view();
            assert(s["monk"][seat][1]==(route==3?4:route));
            assert(s["fighters"][seat]["maxHp"]==290);
            assert(s["fighters"][1-seat]["hp"]==265-(route==1?60:route==2?52:69));
        }
    }
    {
        Match m(5,0,12);
        run(m,countdown);
        run(m,48,Right,Left);
        run(m,4,Left,Strike);
        auto s=m.view();
        assert(s["monk"][0][2]==1 && s["monk"][0][6]==30 && s["fighters"][0]["hp"]==290);
        run(m,1,Strike);
        run(m,4);
        s=m.view();
        assert(s["fighters"][0]["pose"]==Karma && s["fighters"][1]["pose"]==Stunned);
        assert(s["fighters"][1]["damage"]==20);
    }
    {
        Match m(5,1,12,HammerKit::Aligned,true,true,false);
        run(m,countdown);
        run(m,1,Skill);
        auto s=m.view();
        assert(!s.isMember("monk") && s["fighters"][0]["maxHp"]==275);
        assert(s["fighters"][0]["pose"]==Special && s["fighters"][0]["cool"]==195);
    }
    for (int seat : {0,1}) {
        Match m(seat?0:4,seat?4:0,33);
        run(m,countdown);
        run(m,44,Right,Left);
        auto press = [&](int n,int key){run(m,n,seat?0:key,seat?key:0);};
        press(38,Strike);
        press(14,0);
        press(1,Skill|(seat?Right:Left));
        const auto row = m.view()["volt"][seat];
        assert(row[2]==0 && row[14]==90);
        press(8,0);
        press(1,Alt);
        assert(m.view()["fighters"][seat]["pose"]==Burst);
        press(80,0);
        assert(m.view()["volt"][seat][13]==row[13] && m.view()["volt"][seat][14]==1);
        press(1,0);
        assert(m.view()["volt"][seat][14]==0);
    }
    for (int seat : {0,1}) for (int route : {1,2,3}) {
        Match m(seat?0:4,seat?4:0,33);
        run(m,countdown);
        run(m,44,Right,Left);
        auto press = [&](int n,int key){run(m,n,seat?0:key,seat?key:0);};
        press(50,Strike);
        int back = seat ? Right : Left;
        if (route == 3) press(4,back);
        press(17,Strike | (route == 3 ? back : route == 2 ? Up : 0));
        auto s = m.view();
        assert(s["volt"][seat][1] == route && s["volt"][seat][2] == 3);
        assert(s["fighters"][1-seat]["damage"] == (route == 1 ? 23 : route == 2 ? 16 : 18));
        assert(s["strikes"][1+3*seat] == 4);
    }
    {
        Match m(4,0,33,HammerKit::Aligned,true,false);
        run(m,countdown);
        run(m,1,Low|Skill);
        assert(!m.view().isMember("volt") && m.view()["fighters"][0]["pose"] == Secret);
    }
    {
        Match m(7,0,33);
        run(m,countdown);
        run(m,44,Right,Left);
        run(m,30,Low|Alt);
        assert(m.view()["impact"]==(int(Impact::Periodic)<<4));
        run(m,90);
        assert(m.view()["impact"]==(int(Impact::Critical)<<4));
        assert(m.view()["fighters"][1]["damage"]==15);
        run(m,47);
        assert(!m.view().isMember("impact"));
    }
    {
        Match m(7,0,55);
        run(m,countdown);
        run(m,81,Strike);
        for(int i=0;i<29;++i)m.step();
        run(m,30,Strike);
        assert(m.view()["fighters"][1]["hp"]==259);
        run(m,1);
        run(m,1,Strike);
        run(m,21);
        m.input(0,Strike);
        m.input(0,0);
        run(m,5);
        assert(m.view()["music"][0][0]==1);
        run(m,1);
        assert(m.view()["music"][0][0]==2);
    }
    // Late guard input must reconstruct both a projectile and fatigue.
    {
        Timeline early(7,0,55), late(7,0,55);
        for (int t=0;t<countdown+113;++t) {
            const int age=t-countdown;
            if(age>=0){
                for(auto* game : {&early,&late}) {
                    if(age%27<2) assert(game->input(0,age%27?0:Strike,1+2*(age/27)+age%27,t));
                    if(age<=96 && age%12==0) assert(game->input(1,age==96?0:Right,1+age/12,t));
                }
                if(age==102) assert(early.input(1,Right,10,t));
                if(age==109){
                    assert(early.view()["fighters"][0]["fatigue"].asInt()>0);
                    assert(late.view()["fighters"][0]["fatigue"]==0);
                    assert(late.input(1,Right,10,t-7));
                }
            }
            early.step();
            late.step();
            if(age>=109)assert(early.view(true)==late.view(true));
        }
        assert(early.view()["fighters"][0]["fatigue"].asInt()>0);
        assert(early.view()["music"][0][11]==0);
    }
    {
        Match m(7,0,55);
        run(m,countdown);
        for(int i=0;i<132;++i)run(m,1,i%27?0:Strike);
        assert(m.view()["fighters"][0]["rage"]==100);
        run(m,1,Ultimate|Strike,Right);
        int stuns=0;
        for(int i=1;i<240;++i){
            run(m,1,Strike,Right);
            const auto f=m.view()["fighters"];
            assert(f[0]["pose"]==Finisher && f[0]["fatigue"]==0 && f[0]["pressure"]==0);
            if(f[1]["pose"]==Stunned && f[1]["age"]==0){
                assert(f[1]["lock"]==60 && f[1]["damage"]==11);
                ++stuns;
            }
        }
        assert(stuns==2);
        run(m,1);
        assert(m.view()["music"][0][10]==18);
    }
    // Drive a passive target all the way to the wall in either direction.
    for (int seat : {0,1}) for (bool tap : {false,true}) {
        Match m(seat?0:3,seat?3:0,17);
        const int forward = seat ? Left : Right;
        run(m,countdown);
        run(m,168,forward,forward);
        for (int t=0;t<54;++t) {
            const int key = forward | ((!tap || t%16==0) ? Strike : 0);
            run(m,1,seat?0:key,seat?key:0);
            if (t==(tap?18:15)) {
                const auto v=m.view();
                assert(v["jade"][seat][14]==m.ticks());
                const int delta=v["fighters"][seat]["x"].asInt()-v["fighters"][1-seat]["x"].asInt();
                assert((seat?-delta:delta)>=64);
            }
        }
        const auto o=m.view()["fighters"][1-seat];
        assert(o["hp"]==225 && o["pose"]==Reeling);
    }
    // Jade commits to a route on the first tap, not on every held frame.
    for (int seat : {0,1}) for (int route : {1,2,3}) {
        Match m(seat ? 0 : 3,seat ? 3 : 0,878);
        auto play=[&](int n,int key){run(m,n,seat?0:key,seat?key:0);};
        const int forward=seat?Left:Right;
        run(m,countdown);
        play(54,forward);
        m.input(seat,Strike|(route==2?forward:route==3?Up:0));
        m.input(seat,0);
        m.step();
        play(15,Strike);
        const auto mid=m.view();
        assert(mid["jade"][seat][1]==route && mid["strikes"][0].asUInt()==878);
        assert(mid["fighters"][1-seat]["damage"]==8);
        assert(mid["fighters"][seat]["dir"]==((seat==1)^(route==2)?-1:1));
        play(28,Strike);
        const auto o=m.view()["fighters"][1-seat];
        assert(o["hp"]==265-40 && o["pose"]==(route==1?Stunned:route==2?Reeling:Knocked));
    }
    for (int block : {0,int(LegacyGuard)}) {
        Match m(3,0,17);
        run(m,countdown);
        run(m,35,Right);
        run(m,16,Skill,block);
        const auto start=m.view();
        assert(start["fighters"][0]["x"]<start["fighters"][1]["x"]);
        assert((start["jade"][0][2].asInt()>0)==!block);
        run(m,1,0,block);
        run(m,1,Skill,block);
        const auto end=m.view()["fighters"];
        assert((end[0]["x"]>end[1]["x"])==!block);
        assert(end[1]["hp"]==start["fighters"][1]["hp"] && end[0]["cool"]==151);
    }
    {
        Match m(3,0,17);
        run(m,countdown);
        run(m,28,Right);
        run(m,31,Alt);
        assert(m.view()["fighters"][1]["hp"]==245);
        run(m,26,Left);
        const auto v=m.view();
        assert(v["jade"][1][0].asInt()>0 && v["fighters"][1]["hp"]==245);
        run(m,1,Low|Alt);
        assert(m.view()["fighters"][0]["pose"]==Idle);
        run(m,170);
        run(m,1,Low|Alt);
        assert(m.view()["fighters"][0]["pose"]==Secret && m.view()["fighters"][0]["altCool"]==228);
        run(m,40,Alt);
        assert(m.view()["fighters"][0]["pose"]==Idle);
    }
    {
        // Both returns refresh 30 movement ticks. Retreat still blocks
        // in place, and the fighter can attack during the remaining ticks.
        for (int key : {int(Left),int(Right),int(Strike),int(Skill),int(Jump)}) {
            Match m(3,0,17);
            run(m,countdown);
            run(m,28,Right);
            run(m,43,Alt);
            assert(m.view()["jade"][1][0]==30);
            run(m,6,0,Left);
            assert(m.view()["jade"][1][0]==30 && m.view()["fighters"][1]["hp"]==245);
            run(m,8,0,key);
            const auto o=m.view()["fighters"][1];
            assert(o["x"]==735 && o["y"]==0 && m.view()["jade"][1][0]==22);
            if (key==Right) assert(o["pose"]==Block);
            if (key==Strike) assert(o["pose"]==Punch);
            if (key==Skill) assert(o["pose"]==Special);
            if (key==Left) {
                run(m,22,0,Left);
                assert(m.view()["fighters"][1]["x"]==735 && m.view()["jade"][1][0]==0);
                run(m,1,0,Left);
                assert(m.view()["fighters"][1]["x"]==730);
            }
        }
    }
    {
        Match old(3,6,17,HammerKit::Aligned,false);
        run(old,countdown);run(old,1,Low|Skill);
        assert(!old.view().isMember("jade") && old.view()["fighters"][0]["pose"]==Secret);
        Timeline early(3,3,17), late(3,3,17);
        for (int i=0;i<countdown+70;++i) {
            if (i==countdown) assert(early.input(0,Alt,1,countdown));
            if (i==countdown+7) assert(late.input(0,Alt,1,countdown));
            early.step();late.step();
            if (i>=countdown+7) assert(early.view()==late.view());
        }
    }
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
        assert(m.view()["impact"]==(int(Impact::Critical) << (4*(1-seat))));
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
        assert(out["fighters"][1]["hp"]==245 && out["ice"][1][6]==0);
        for(int i=0;i<65 && !m.view()["ice"][1][6].asInt();++i)run(m,1);
        assert(m.view()["ice"][1][6]==90 && m.view()["fighters"][1]["hp"]==245);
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
        assert(v["fighters"][1]["hp"]==247 && v["ice"][1][6]==0);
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
        const int damage[]={10,11,13,24};
        for (int n=0;n<4;++n) {
            strike(n==0?4:n==3?19:16);
            auto s=chain.view();
            assert(s["strikes"][1+3*seat]==sign*(n+1));
            assert(s["strikes"][3+3*(1-seat)]==sign*(n+1));
            assert(s["fighters"][1-seat]["damage"]==damage[n]);
            assert(s["fighters"][seat]["rage"]==20*(n+1));
            if (n==3) {
                assert(s["fighters"][1-seat]["pose"]==(sign>0?Reeling:Knocked));
                assert(s["fighters"][1-seat]["hp"]==207);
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
        assert(v["fighters"][1]["pose"]==Block && v["fighters"][1]["hp"]==244);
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
        assert(enemy()["y"]==0 && player()["y"]==0 && enemy()["hp"]==235);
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
            assert(v["fighters"][1]["pose"]==Reeling && v["fighters"][1]["damage"]==24);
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
    assert(corner.view()["fighters"][0]["hp"]==255);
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
    assert(skills.view()["fighters"][0]["hp"]==245);
    run(skills,55,Right,0);
    run(skills,23,Skill,0);
    assert(skills.view()["fighters"][1]["hp"]==255);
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
            run(battle,1,f[1]["x"].asInt()-f[0]["x"].asInt()>100?Right:id==7 && !(i%2)?0:Strike);
        }
        int before=battle.view()["fighters"][1]["hp"].asInt();
        auto ready=battle.view()["fighters"][0];
        assert(ready["rage"]==100);
        if(id==9||id==10){
            assert(!ready["canUlt"].asBool());
            run(battle,1,Ultimate);
            assert(battle.view()["fighters"][0]["rage"]==100);
            run(battle,34); // An unrelated earlier knockdown still protects the target.
        }
        assert(battle.view()["fighters"][0]["canUlt"].asBool());
        run(battle,1,Ultimate);
        auto spent=battle.view()["fighters"][0];
        assert(spent["rage"]==0 && spent["pose"]==Finisher && !spent["canUlt"].asBool());
        run(battle,45,Ultimate);
        auto after=battle.view()["fighters"];
        if (id==7) {
            assert(after[0]["pose"]==Finisher && after[1]["hp"]==before);
            run(battle,48,Low|Strike);
            assert(battle.view()["music"][0][10]==18);
            after=battle.view()["fighters"];
            assert(after[1]["hp"].asInt()<before);
        } else if(id==10){
            assert(after[0]["pose"]==Theatre);
            run(battle,105);
            after=battle.view()["fighters"];
            assert(before-after[1]["hp"].asInt()==80);
        } else if(id==9){
            assert(after[0]["pose"]==Petals);
            run(battle,116);
            after=battle.view()["fighters"];
            assert(before-after[1]["hp"].asInt()==90);
        } else if (id==0 || id==1 || id==6 || id==8) assert(after[1]["hp"].asInt()<before);
        else assert(after[0]["buffLeft"].asInt()>0);
        assert(after[0]["rage"]==0 && after[0]["pose"]!=Finisher);
        run(battle,1,Alt);
        assert(battle.view()["fighters"][0]["pose"]==(id==2 ? Orbit : id==8?Drink:Burst));
        run(battle,id==2 ? 120 : id==8?34:id==9?54:30);
        run(battle,1,Low|Skill);
        assert(battle.view()["fighters"][0]["pose"]==(id==5?YieldPalm:id==3||id==4||id==7||id==8?Special:Secret));
        auto p=battle.view()["fighters"][0];
        assert(p["altCool"].asInt()>0 && p["cool"].asInt()>0);
        if (id==8) assert(p["secretCool"]==0);
        else assert(p["secretCool"]==p[id==3||id==4||id==5||id==7?"altCool":"cool"]);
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
            const int recovery=id==5?48:40;
            run(cd,recovery);
            run(cd,1,secretFirst ? Skill : Low|Skill);
            auto p=cd.view()["fighters"][0];
            assert(p["pose"]==Idle && p["cool"]==duration-recovery-1);
            if (id==8) assert(p["secretCool"]==0); // Independent counter.
            else assert(p["secretCool"]==p[id==3||id==4||id==5||id==7?"altCool":"cool"]);
            run(cd,1,Alt);
            assert(cd.view()["fighters"][0]["pose"]==(id==8?Drink:Burst));
            run(cd,duration-recovery-3);
            assert(cd.view()["fighters"][0]["cool"]==1);
            run(cd,1,secretFirst ? Skill : Low|Skill);
            auto ready=cd.view()["fighters"][0];
            assert(ready["pose"]==(id==5?YieldPalm:secretFirst||id==3||id==4||id==7||id==8?Special:Secret) && ready["cool"]==duration);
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
    assert(req("a","fighter",fighterCount).reply["error"]=="invalid");
    assert(req("a","fighter",6).reply["error"]=="invalid");
    req("a","fighter",5);
    const auto firstDeadline=req("b","join").pickDeadline;
    assert(req("c","join").reply["error"]=="full");
    assert(req("a","ready").startArena.empty());
    assert(req("a","fighter").reply["error"]=="phase");
    auto start=req("b","ready");
    assert(start.startArena=="arena");
    assert(finishArenaPick("arena",firstDeadline,firstDeadline).startArena.empty());
    assert(start.reply["room"]["state"]["fighters"][0]["id"]==5);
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
    assert(pick("host","ready",fighterCount).reply["error"]=="invalid");
    assert(pick("host","ready",6).reply["error"]=="invalid");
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
    for(bool support : {false,true}){
        const std::string room=support?"qian":"qian-mixed";
        auto play=[&](int seat,const char* op){
            Json::Value q;
            q["requestId"]="bells";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;
            if(!seat||support)q["arenaQian"]=1;
            if(std::string(op)=="ready")q["fighter"]=seat?1:10;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        play(0,"create");play(1,"join");
        auto pick=play(0,"ready");
        if(!support){assert(pick.reply["error"]=="update_client");continue;}
        auto started=play(1,"ready");
        assert(started.startArena==room && started.reply["room"]["arenaQian"]==1);
        const auto state=advanceArena(room).update["state"];
        assert(state["qian"][0].size()==3 && state["qian"][1].size()==0);
    }
    for(bool support : {false,true}){
        const std::string room=support?"ling":"ling-mixed";
        auto play=[&](int seat,const char* op){
            Json::Value q;
            q["requestId"]="bells";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;
            if(!seat||support)q["arenaLing"]=1;
            if(std::string(op)=="ready")q["fighter"]=seat?1:9;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        play(0,"create");play(1,"join");
        auto pick=play(0,"ready");
        if(!support){assert(pick.reply["error"]=="update_client");continue;}
        auto started=play(1,"ready");
        assert(started.startArena==room && started.reply["room"]["arenaLing"]==1);
        const auto state=advanceArena(room).update["state"];
        assert(state["ling"][0].size()==7 && state["ling"][1].size()==2);
    }
    for (bool support : {false,true}) {
        const std::string room=support?"shen":"shen-mixed";
        auto join=[&](int seat,const char* op){
            Json::Value q;
            q["requestId"]="cap";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;
            q["arenaShen"]=(!seat || support)?2:1;
            if (std::string(op)=="ready") q["fighter"]=seat?4:8;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        join(0,"create"); join(1,"join");
        const auto pickSword=join(0,"ready");
        if (!support) {
            assert(pickSword.reply["error"]=="update_client");
            continue;
        }
        const auto started=join(1,"ready");
        assert(started.startArena==room && started.reply["room"]["arenaShen"]==2);
        const auto compact=advanceArena(room).update["state"];
        assert(compact["shen"][0].size()==9 && compact["shen"][1].size()==0);
    }
    for (bool support : {false,true}) {
        const std::string room=support?"monk":"monk-mixed";
        auto join=[&](int seat,const char* op){
            Json::Value q;
            q["requestId"]="cap";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;
            if (!seat || support) q["arenaMonk"]=1;
            if (std::string(op)=="ready") q["fighter"]=seat?4:5;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        join(0,"create");join(1,"join");join(0,"ready");
        const auto start=join(1,"ready");
        assert(start.startArena==room);
        const auto state=start.reply["room"]["state"];
        assert(state.isMember("monk")==support);
        const auto compact=advanceArena(room).update["state"];
        assert(compact.isMember("fightersV1") && compact.isMember("monk")==support);
        if (support) {
            assert(compact["monk"][0].size()==21 && compact["monk"][1].size()==1);
            assert(compact["strikes"].size()==7);
        }
        join(0,"leave");
    }
    for (bool support : {false,true}) {
        const std::string room=support?"volt":"volt-mixed";
        auto join=[&](int seat,const char* op){
            Json::Value q;
            q["requestId"]="cap";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;
            q["arenaVolt"]=(!seat || support) ? 2 : 1;
            if (std::string(op)=="ready") q["fighter"]=seat?5:4;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        join(0,"create");join(1,"join");join(0,"ready");
        const auto start=join(1,"ready");
        assert(start.startArena==room);
        const auto state=start.reply["room"]["state"];
        assert(state.isMember("volt")==support);
        const auto compact=advanceArena(room).update["state"];
        assert(compact.isMember("fightersV1") && compact.isMember("volt")==support);
        if (support) {
            assert(compact["volt"][0].size()==15 && compact["volt"][1].size()==1);
            assert(compact["strikes"].size()==7);
        }
        join(0,"leave");
    }
    for (bool support : {false,true}) {
        const std::string room=support?"jade":"jade-mixed";
        auto join=[&](int seat,const char* op){
            Json::Value q;
            q["requestId"]="cap";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;
            if (!seat || support) q["arenaJade"]=3;
            if (std::string(op)=="ready") q["fighter"]=seat?5:3;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        join(0,"create");join(1,"join");join(0,"ready");
        const auto start=join(1,"ready");
        assert(start.startArena==room);
        const auto state=start.reply["room"]["state"];
        assert(state.isMember("jade")==support);
        const auto compact=advanceArena(room).update["state"];
        assert(compact.isMember("fightersV1") && compact.isMember("jade")==support);
        if (support) {
            assert(compact["jade"][0].size()==15 && compact["jade"][1].size()==1);
            assert(compact["strikes"].size()==7);
        }
        join(0,"leave");
    }
    for (bool support : {false,true}) {
        const std::string room=support?"music":"music-mixed";
        auto send=[&](int seat,const char* op,int fighter=0){
            Json::Value q;
            q["requestId"]="cap";q["op"]=op;q["game"]="arena";q["roomId"]=room;
            q["arenaStream"]=1;q["rollback"]=1;q["fighter"]=fighter;
            q["arenaMusic"]=(!seat || support) ? 2 : 1;
            return handleGameRoom(room+std::to_string(seat),q,[room]{return room;});
        };
        send(0,"create");
        const auto join=send(1,"join");
        assert(join.reply["room"].isMember("arenaMusic")==support);
        if(!support){
            assert(send(0,"fighter",7).reply["error"]=="update_client");
            assert(send(0,"ready",7).reply["error"]=="update_client");
        }else{
            send(0,"ready",7);
            send(1,"leave");
            auto again=send(1,"join");
            assert(again.reply["room"]["players"][0]["fighter"]==0);
            assert(!again.reply["room"]["players"][0]["ready"].asBool());
            send(0,"ready",7);
            assert(send(1,"ready",7).startArena==room);
            auto compact=advanceArena(room).update["state"];
            assert(compact.isMember("fightersV1") && compact["music"][0].size()==13);
            assert(compact["music"][1].size()==13);
        }
        send(0,"leave");
    }
    std::cout<<"Arena combat, timing, arbitration and room checks passed\n";
}
CPP
"$tmp/test"
