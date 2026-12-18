#include "Arena.h"
#include <algorithm>
#include <cstdlib>
#include <random>

namespace arena {
namespace {
// Keep the order and integer tick values in sync with the offline simulation.
enum Kind { Dash=1, Bolt, Wave, Armor, Haste, Fury, Regen, Storm, Rage, Hook, Slam, Overload, Golden };
constexpr int reversalTicks = 16, wheelBuffer = 1024, wheelSpeed = 13;
constexpr int trapTicks = 90, eclipseHit = 38, eclipseDuration = 54;
bool bound(int p) { return p == SilkNet || p == Theatre || p == Ensnared || p == Petals || p == Suspended || p == Pulled || p == Trapped || p == Sealed || p == Frozen || p == Rooted; }
bool controlled(int p) { return bound(p) || p == Lifted || p == Launched || p == Stunned || p == Reeling || p == Knocked || p == IceLift; }
constexpr int jadeDamage[] = {0,7,8,9,16};
constexpr int frostDamage[] = {0,8,9,10,18};
constexpr std::array<int,5> rebounds = {12,9,7,5,3};
constexpr int stormTicks = 120, stormInterval = 15;
constexpr int comboDamage[] = {0,10,11,13,24};
constexpr int linkWindow = rate / 2;
// Copy the PRNG state with the match. Rollback must replay the original
// branch even when a late block changes where a sequence starts.
void openString(Fighter& f, std::uint32_t& x) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    if (f.cragReach) {
        f.chain = 1;
        f.route = 1 + x % 3;
    } else if (f.id == 1) {
        f.chain = 1;
        f.route = x < 0x80000000u ? 1 : x < 0xc0000000u ? 2 : 3;
    } else {
        f.chain = x < 3006477107u ? 1 : -1;
    }
}
// Power: speed for dash/bolt, radius for wave, ticks for buffs.
// Control: positive = stun ticks, negative = launch velocity.
struct Move { int kind, damage, power, control, cooldown = 0; };
struct Hero { int hp, speed, punch, tempo; Move moves[4]; };
constexpr Hero heroes[] = {
    {265, 5, 11, 16, {{Dash,25,15,0,180}, {Wave,18,170,30,270}, {Bolt,18,12,0}, {Dash,60,26,-13,0}}}, // blaze
    {280, 5, 9, 16, {{Bolt,20,16,0,180}, {Wave,19,182,20,240}, {Bolt,9,7,0}, {Storm,5,162,0}}}, // frost
    {295, 4, 12, 24, {{Hook,8,480,60,300}, {Slam,22,206,0,360}, {Hook,8,480,60}, {Rage,0,300,0}}}, // crag
    {260, 7, 10, 12, {{Dash,22,19,0,132}, {Bolt,18,16,0,195}, {Wave,23,165,-11}, {Haste,0,420,0,0}}}, // jade
    {250, 6, 12, 17, {{Dash,21,17,24,186}, {Bolt,19,18,0,252}, {Wave,23,195,-12}, {Fury,0,390,0,0}}}, // volt
    {275, 4, 10, 17, {{Bolt,17,9,-10,195}, {Dash,20,14,0,216}, {Wave,19,192,42}, {Regen,0,360,0,0}}}, // tide
    {270, 6, 9, 15, {{Wave,17,215,28,204}, {Bolt,16,13,0,198}, {Dash,18,17,-10}, {Wave,37,354,78,0}}}, // petal
    {250, 4, 6, 27, {{Wave,12,155,0,240}, {Wave,0,155,0,480}, {Wave,5,155,0}, {Storm,8,240,0}}}, // mengli
    {235,6,10,17,{{Wave,16,0,0,240},{Wave,0,0,0,150},{Wave,26,182,0,150},{Wave,52,500,0}}}, // shen
    {240,6,9,15,{{Wave,8,360,0,420},{Wave,32,245,0,330},{Wave,16,360,33,420},{Wave,80,390,0}}}, // ling
    {238,5,9,17,{{Wave,15,344,0,360},{Wave,15,224,0,420},{Wave,15,344,0,360},{Wave,80,380,0}}}, // qian
};
static_assert(sizeof(heroes)/sizeof(Hero) == fighterCount, "Missing fighter");
// Older app builds replay the original kit. Negotiate once before frame zero.
const Hero& fighterSpec(const Fighter& f) {
    static constexpr Hero oldCrag{295,4,12,24,{{Wave,18,160,-12,300}, {Dash,16,11,34,360},
                                               {Wave,15,242,0}, {Armor,0,360,0}}};
    static constexpr Hero jade{260,7,10,13,{{Dash,18,19,0,168}, {Bolt,10,18,0,228},
                                            {Wave,16,165,0}, {Haste,0,420,0}}};
    static constexpr Hero volt{250,6,12,17,{{Dash,18,17,24,210}, {Bolt,17,21,0,240},
                                            {Wave,3,120,0}, {Overload,0,360,0}}};
    static constexpr Hero monk{290,4,10,19,{{Wave,15,162,36,300}, {Bolt,16,20,0,330},
                                            {Wave,20,155,48}, {Golden,0,360,0}}};
    if (f.monkKit) return monk;
    if (f.voltKit) return volt;
    if (f.jadeKit) return jade;
    return f.id == 2 && !f.cragReach ? oldCrag : heroes[f.id];
}
int slot(int pose) {
    switch (pose) {
        case Special: return 0;
        case Burst: return 1;
        case Secret: return 2;
        case Finisher: return 3;
        default: return -1;
    }
}
void pose(Fighter& f, int value) {
    if (f.pose != value) {
        f.pose = value;
        f.age = 0;
        f.connected = false;
    }
}
int clampX(int x) { return std::clamp(x, 48, 952); }
int duration(const Fighter& f) {
    if(f.pose==Theatre||f.pose==Ensnared)return 131;
    if(f.pose==SilkNet)return 54;
    if(f.id==10){
      if(f.pose==Punch)return f.chain==4?26:17;
      if(f.pose==Special||f.pose==Secret)return 23;
      if(f.pose==Exchange)return 18;
    }
    if(f.pose==Suspended||f.pose==Petals)return 142;
    if(f.id==9){
      if(f.pose==Punch)return f.chain==4?23:15;
      if(f.pose==Special||f.pose==Secret)return 30;
      if(f.pose==Burst)return 54;
      if(f.pose==Plunge)return 36;
      if(f.pose==Finisher)return 37;
    }
    if(f.id==8){
      if(f.pose==Punch)return f.chain==4?24:17;
      if(f.pose==Drink)return 34;
      if(f.pose==Lean)return 30;
      if(f.pose==DrawBack)return 20;
      if(f.pose==Ghost)return 22;
      if(f.pose==Special)return 26;
      if(f.pose==CrossCut)return 17;
      if(f.pose==Moon)return 43;
      if(f.pose==Split)return 62;
      if(f.pose==Finisher)return 35;
    }

    if (f.monkKit) {
        if (f.pose == Punch) return f.chain == 4 ? 31 : 19;
        if (f.pose == YieldPalm || f.pose == Transfer) return f.focus ? 72 : 48;
        if (f.pose == Gather) return 38;
        if (f.pose == Dive) return 29;
        if (f.pose == Riposte || f.pose == Karma) return 19;
        if (f.pose == Burst) return 26;
        if (f.pose == Finisher) return 22;
        if (f.pose == Heaven) return 48;
    }
    if (f.voltKit) {
        if (f.pose == Punch) return f.chain == 4 ? (f.buff == Overload ? 23 : 26) : f.buff == Overload ? 15 : 17;
        if (f.pose == Special) return 23;
        if (f.pose == Burst || f.pose == Stake) return 25;
        if (f.pose == Counter) return f.barrier ? 8 : 30;
        if (f.pose == Finisher) return 18;
        if (f.pose == Judgment) return 38;
    }
    if (f.id == 7 && slot(f.pose) >= 0) return f.pose == Finisher ? 240 : 14;
    if (f.jadeKit) {
        if (f.pose == Punch) {
            const int frames = f.chain == 4 ? 22 : 13;
            if (f.buff != Haste) return frames;
            const int elapsed = 420-f.buffLeft-f.age;
            return ((elapsed*27/20+frames)*20+26)/27 - elapsed;
        }
        if (f.pose == Special) return 20;
        if (f.pose == Secret) return 16;
        if (f.pose == Finisher) return 15;
    }
    if (f.cragReach) {
        if (f.pose == Special || f.pose == Secret) return 37;
        if (f.pose == Burst) return 34;
        if (f.pose == Finisher) return 14;
        if (f.pose == Volley) return 33;
        if (f.pose == Orbit) return 120;
    }
    switch (f.pose) {
        case Punch: return std::abs(f.chain)==4 ? 26 : f.buff == Haste ? 10 : heroes[f.id].tempo;
        case Kick: return 21;
        case Special: case Burst: case Secret: return 30;
        case Finisher: return 38;
        case Dragon: return 36;
        case Wheel: return 30;
        case Eclipse: return eclipseDuration;
        case Lifted: case Trapped: case Sealed: return f.lock;
        case Hurt: return std::abs(f.blow)==3 ? 12 : 8;
        case Frozen: case Rooted: case IceLift:
        case Reeling: case Knocked: return f.lock;
        case Pulled: case Launched: case Stunned: return f.lock;
        case Rising: return 26;
        case Sweep: return 23;
        default: return 0;
    }
}
bool canUlt(const Fighter& f, bool trapped = false) {
    if (f.buff == Golden || (f.voltKit && f.buff == Overload)) return !f.fatigue && !f.y && !duration(f);
    return !(f.jadeKit && f.buff == Haste) && f.buff != Rage && !f.fatigue && f.rage == 100 && !f.y && (!duration(f) || (f.pose == Punch && f.connected)
        || (f.pose == Wheel && trapped))
        && (heroes[f.id].moves[3].kind != Bolt || f.orb < 0);
}
// Mirror rules.js. A guarded fourth strike advances the chain but cannot link.
bool captureLink(const Fighter& f, const Fighter& o) {
    return (f.id == 9 || f.id == 10) && f.rage == 100 && !f.fatigue && f.pose == Punch &&
        f.chain == 4 && f.connected && o.blow == 4 && !o.blocked && o.age < 16 &&
        (o.pose == Stunned || o.pose == Launched || o.pose == Knocked) && o.resist == o.lock+60-o.age;
}
bool captureProtected(const Fighter& o) {
    return o.resist > 0 || controlled(o.pose) || o.land == 18 || o.buff == Armor ||
        o.pose == Finisher || o.pose == Eclipse || o.pose == Split;
}
bool readyUltimate(const Fighter& f, const Fighter& o) {
    if (f.id == 9 || f.id == 10) return captureLink(f,o) || (!captureProtected(o) && canUlt(f));
    return canUlt(f,o.pose == Trapped);
}
bool singing(const Fighter& f) { return f.id == 7 && f.pose == Finisher; }
int mitigated(const Fighter& f, int damage) {
    if (f.buff == Golden) return (damage*11+19)/20;
    if (singing(f) || f.land == 18) return (damage*3+9)/10;
    return f.ward ? (damage*7+9)/10 : damage;
}
int boost(const Fighter& f, int damage) {
    return f.buff == Fury ? damage * 3 / 2 : damage;
}
struct Hit {
    int damage = 0, control = 0;
    bool normal = false;
    int effect = Idle, position = 0, blow = 0, route = 0;
    bool crag = false, jade = false;
    Impact impact = normal ? Impact::Basic : Impact::Skill;
};
Hit tagged(Hit hit, Impact kind) {
    hit.impact = kind;
    return hit;
}
Hit swordHit(int damage,int control,int blow,int effect,Impact kind) {
    return tagged({damage,control,blow!=0,effect,0,blow},kind);
}
  // Both clients and the authority advance these counters at 60 Hz.
  // The marionette is a second attack origin, never a second hurtbox.
void loomAction(Fighter& f,int keys,bool air,int dx,int tick){
    if(!air&&(keys&Skill)&&!f.cool){
      f.cool=heroes[10].moves[0].cooldown;
      f.dollX=clampX(f.x+f.dir*344);f.thread=252;
      pose(f,keys&Low?Secret:Special);
    }else if(!air&&(keys&Alt)&&!f.altCool){
      f.altCool=heroes[10].moves[1].cooldown;
      if((keys&Low)&&f.thread>8&&!f.gust&&!f.tether){
        pose(f,Exchange);
      }else pose(f,Burst);
    }else if(keys&Strike){
      if(air){pose(f,Kick);return;}
      f.chain=f.chain&&tick<=f.linkUntil&&f.chain<4?f.chain+1:1;
      f.route=f.chain!=4?0:keys&Up?2:keys&Low?3:dx==f.dir?1:0;
      f.linkUntil=0;pose(f,Punch);
    }else pose(f,air?Air:dx&&!f.gust&&!f.tether?Walk:Idle);
  }
void loomMove(Fighter& f){
    if(f.thread&&!--f.thread)f.dollX=-1;
    if(f.pose==Exchange&&f.age==6&&f.thread&&!f.gust&&!f.tether){
      const auto x=f.x;f.x=f.dollX;f.dollX=x;f.dir=-f.dir;
    }
  }
Hit loomHit(Fighter& f,const Fighter& o,int dx,int dy){
    const auto n=f.age;
    if(f.pose==Theatre&&o.pose==Ensnared){
      if(n==22||n==39||n==56||n==73||n==90)return swordHit(9,0,0,Orbit,Impact::Ultimate);
      if(n==113)return swordHit(29,0,0,Orbit,Impact::Ultimate);
      return {};
    }
    if(f.connected)return {};
    const int follow=f.pose==Punch&&f.chain>1?(f.chain-1)*10:0;
    const auto dist=std::abs(o.x-f.dollX);
    const auto inReach=f.thread?dist<=151+follow:dx>=0&&dx<=174+follow;
    if(f.pose==Punch&&f.chain&&std::abs(dy)<=106){
      const auto last=f.chain==4;
      const auto start=last?7:4;
      if(n<start||n>start+4||!inReach)return {};
      f.connected=true;
      if(!last)return swordHit(8+f.chain,0,f.chain,Idle,Impact::Basic);
      if(f.route==1)return swordHit(22,18,4,Shove,Impact::Critical);
      if(f.route==2)return swordHit(17,-15,4,Idle,Impact::Critical);
      return swordHit(f.route==3?18:24,f.route==3?40:29,4,FallPalm,Impact::Critical);
    }
    if(f.pose==Kick&&n>=4&&n<12&&inReach&&std::abs(dy)<=130){
      f.connected=true;return swordHit(12,0,0,Kick,Impact::Basic);
    }
    if((f.pose==Special||f.pose==Secret)&&n>=2&&n<=13&&o.y<=85){
      const auto reach=(std::min)(344,38+n*25);
      if(dx>=0&&std::abs(dx-reach)<=44){
        f.connected=true;return swordHit(15,0,0,Special,Impact::Skill);
      }
    }
    if(f.pose==Burst&&n==12&&o.y<=109){
      const auto between=f.thread&&(o.x-f.x)*(o.x-f.dollX)<=0;
      if(between||std::abs(dx)<=224||inReach){
        f.connected=true;return swordHit(between?21:15,0,0,Burst,Impact::Skill);
      }
    }
    if(f.pose==Finisher&&n==15&&o.y<=125&&(std::abs(dx)<=380||inReach)){
      f.connected=true;return swordHit(6,0,0,Finisher,Impact::Ultimate);
    }
    return {};
  }
void capture(Fighter& f, Fighter& o) {
    f.y=f.vy=f.tether=o.y=o.vy=o.tether=o.buffered=o.chain=o.linkUntil=0;
    if (f.id == 10) {
        f.thread=0; f.dollX=-1;
        pose(f,Theatre); pose(o,Ensnared);
    } else {
        o.x=o.pullTo=clampX(f.x+f.dir*84); o.dir=-f.dir;
        pose(f,Petals); pose(o,Suspended);
    }
}
void loomFollow(Fighter& f,Fighter& o,Hit h){
    if(!h.damage||f.id!=10||o.blocked||!f.hp||!o.hp)return;
    if(f.pose==Theatre&&o.pose==Ensnared&&f.age==113){
      o.lock=44;o.resist=104;pose(o,Knocked);return;
    }
    if((f.pose!=Finisher&&f.pose!=Burst)||!f.connected)return;
    if(captureProtected(o)){
      if(f.pose==Finisher)f.rage=60;
      return;
    }
    o.y=o.vy=o.buffered=o.chain=o.linkUntil=0;
    if(f.pose==Burst){
      o.resist=114;pose(o,SilkNet);
    }else capture(f,o);
  }
void chargeBells(Fighter& f){
    f.ringPower=f.bells==4?1:0;
    if(f.ringPower)f.bells=f.bellFade=0;
  }
// Resolve before either seat moves, including launchers and puppet hits.
bool linkCapture(Fighter& f, Fighter& o, int dir) {
    if (!(f.pressed & Ultimate) || !captureLink(f,o)) return false;
    f.pressed &= ~Ultimate; f.rage=f.buffered=0; f.dir=dir;
    if (f.id == 9) chargeBells(f);
    capture(f,o);
    return true;
}
void lingAction(Fighter& f,int keys,bool air,int dx,int tick){
    if(!air&&(keys&Skill)&&!f.cool){
      chargeBells(f);f.cool=heroes[9].moves[0].cooldown;
      pose(f,keys&Low?Secret:Special);
    }else if((keys&Alt)&&!f.altCool){
      chargeBells(f);f.altCool=heroes[9].moves[1].cooldown;
      f.kicks=5+2*f.ringPower;
      pose(f,air?Plunge:Burst);
      if(air){f.y=(std::max)(16,f.y);f.vy=0;}
    }else if(keys&Strike){
      if(air){pose(f,Kick);return;}
      f.chain=f.chain&&tick<=f.linkUntil&&f.chain<4?f.chain+1:1;
      if(f.chain==1)f.route=1;
      if(f.chain==2)f.route=keys&Up?2:keys&Low?3:1;
      f.linkUntil=0;pose(f,Punch);
    }else pose(f,air?Air:dx&&!f.gust&&!f.tether?Walk:Idle);
  }
void bellMove(Fighter& f){
    if (f.bellFade > 0 && --f.bellFade == 0 && f.bells > 0 && --f.bells > 0) f.bellFade=60;
    const auto n=f.age;
    // Reach the advertised 245 units on the first kick (100 travel + 145 reach).
    if(f.pose==Burst&&n>=2&&n<=7&&!f.gust&&!f.tether)f.x+=f.dir*(n<=6?20:10);
    if(f.pose==Plunge&&n>=7&&n<=22){
      if(!f.gust&&!f.tether)f.x+=f.dir*9;
      f.y-=((f.y+22-n)/(23-n));
    }
    if(f.pose==Petals||f.pose==Suspended){
      const auto start=f.pose==Petals?15:7;
      f.y=(std::max)(0,(std::min)(135,(std::min)((n-start)*9,(124-n)*9)));
      f.vy=0;
    }
    if(f.tether){
      if(f.tether>72)f.x+=((f.pullTo-f.x)/(f.tether-72));
      else f.x=f.pullTo;
      f.tether--;
    }
  }
Hit lingHit(Fighter& f,const Fighter& o,int dx,int dy){
    const auto n=f.age;
    if(f.pose==Petals&&o.pose==Suspended){
      if(n>=24&&n<=94&&(n-24)%10==0)return swordHit(6,0,0,Orbit,Impact::Ultimate);
      if(n==124)return swordHit(26,0,0,Orbit,Impact::Ultimate);
      if(n==130&&f.ringPower)return swordHit(10,0,0,Orbit,Impact::Critical);
      return {};
    }
    if(f.pose==Burst||f.pose==Plunge){
      if(n==0&&o.tether)f.kicks+=2;
      const auto air=f.pose==Plunge;
      const auto end=air?24:46;
      if(dx<0||dx>(air?155:145)||std::abs(dy)>(air?165:105))return {};
      if(n==end)return swordHit((air?14:12)+4*f.ringPower,air?30:17,0,air?FallPalm:Shove,f.ringPower?Impact::Critical:Impact::Skill);
      for(int i=0;i<f.kicks-1;i++){
        if(n==6+(i*(end-6)/(f.kicks-1)))return swordHit(5,0,0,Flurry,Impact::Skill);
      }
      return {};
    }
    if(f.connected||dx<0)return {};
    if(f.pose==Punch&&f.chain){
      const auto last=f.chain==4;
      const auto start=last?6:3;
      if(n<start||n>start+4||dx>(last?151:132)||std::abs(dy)>102)return {};
      f.connected=true;
      if(!last)return swordHit(8+f.chain,0,f.chain,Idle,Impact::Basic);
      if(f.route==2)return swordHit(16,-14,4,Idle,Impact::Critical);
      if(f.route==3)return swordHit(18,34,4,FallPalm,Impact::Critical);
      return swordHit(23,20,4,Shove,Impact::Critical);
    }
    if(f.pose==Kick&&n>=3&&n<=14&&dx<=141&&std::abs(dy)<=112){
      f.connected=true;return swordHit(12,0,0,Kick,Impact::Basic);
    }
    if((f.pose==Special||f.pose==Secret)&&n==13&&dx<=360&&o.y<=(f.pose==Secret?25:110)){
      f.connected=true;
      if(f.pose==Secret)return swordHit(16,33,0,f.ringPower?BellBreak:FallPalm,Impact::Skill);
      return swordHit(8,0,0,f.ringPower?BellBreak:Special,Impact::Skill);
    }
    if(f.pose==Finisher&&n==14&&dx<=390&&o.y<=125){
      f.connected=true;return swordHit(6,0,0,Finisher,Impact::Ultimate);
    }
    return {};
  }
void lingFollow(Fighter& f,Fighter& o,Hit h){
    if(!h.damage||f.id!=9||o.blocked||!f.hp||!o.hp)return;
    if(h.normal||h.effect==Kick||h.effect==Flurry||h.effect==Shove||(f.pose==Plunge&&h.effect==FallPalm)){
      f.bells=(std::min)(4,f.bells+1);f.bellFade=180;
    }
    if(h.blow==4||h.effect==Shove||h.effect==FallPalm)o.tether=0;
    if(f.pose==Punch&&f.route==3&&h.blow==3&&!f.gust&&!f.tether&&!o.tether&&!bound(o.pose)&&!singing(o)&&o.land!=18){
      const auto side=f.x<o.x?1:-1;
      const auto x=clampX(o.x+side*84);
      if(std::abs(x-o.x)>=64){f.x=x;f.dir=-side;}
    }
    if(f.pose==Punch&&f.route==2&&h.blow==4&&o.pose==Launched&&!f.gust&&!f.tether)f.vy=14;
    if(f.pose==Petals&&o.pose==Suspended){
      if(f.age==(f.ringPower?130:124)){
        o.y=o.vy=0;o.lock=42;o.resist=102;pose(o,Knocked);
      }
      return;
    }
    if((f.pose!=Special&&f.pose!=Finisher)||!f.connected)return;
    if(captureProtected(o)){
      if(f.pose==Finisher)f.rage=60;
      return;
    }
    o.y=o.vy=o.buffered=o.chain=o.linkUntil=0;
    o.pullTo=clampX(f.x+f.dir*84);
    if(f.pose==Special){
      o.tether=88;o.lock=16;pose(o,Stunned);
    }else capture(f,o);
  }
Hit swordStrike(Fighter& f,int dx,int dy) {
    if(f.connected)return {};
    const auto n=f.age;
    if(f.pose==Split){
      if(n==48)return swordHit(64,54,0,Split,Impact::Ultimate);
      return {};
    }
    if(dx<0||std::abs(dy)>(f.pose==Ghost?145:108))return {};
    if(f.pose==Punch){
      const auto last=f.chain==4;
      const auto start=last?7:4;
      const auto reach=last?(f.route==2?147:168):f.chain==3?151:137;
      if(n<start||n>start+5||dx>reach)return {};
      f.connected=true;
      const auto damage=last?(f.route==1?28:f.route==2?19:24):9+f.chain;
      const auto control=last?(f.route==2?-14:24):0;
      return swordHit(damage,control,f.chain,last&&f.route==1?Shove:Idle,last?Impact::Critical:Impact::Basic);
    }
    if((f.pose==Ghost||f.pose==Moon)&&n>=5&&n<=16&&dx<=147){
      f.connected=true;
      if(f.pose==Moon)return swordHit(9,0,0,Idle,Impact::Skill);
      return swordHit(16,0,0,Idle,Impact::Skill);
    }
    if((f.pose==DrawBack||f.pose==CrossCut)&&n>=3&&n<=9&&dx<=182){
      f.connected=true;
      return swordHit(f.pose==DrawBack?26:19,0,0,Idle,Impact::Critical);
    }
    return {};
 }
Hit monkStrike(Fighter& f,const Fighter& o,int dx,int dy) {
    if (f.connected) return {};
    if (f.pose == Dive && !f.y && f.age >= 6) {
        f.connected = true;
        if (std::abs(dx) <= 157 && o.y < 130) {
            const bool center = std::abs(dx) <= 75;
            return {24,center ? 36 : 0,false,center ? FallPalm : Shove};
        }
    }
    if (f.pose == Karma && f.age >= 3 && f.age <= 7 && dx >= 0 && dx <= 184 && std::abs(dy) < 112) {
        f.connected = true;
        return tagged({f.borrow,30},Impact::Critical);
    }
    if (f.pose != Punch || !f.chain) return {};
    const bool last = f.chain == 4;
    const int start = last ? 7 : 4;
    if (f.age < start || f.age > start+4 || dx < 0 || dx > (last ? 158 : 128) || std::abs(dy) > 102) return {};
    f.connected = true;
    constexpr int basic[] = {0,10,11,13}, end[] = {0,26,18,28,35};
    constexpr int control[] = {0,42,48,24,-14}, effect[] = {Idle,Punch,ThrowPalm,Shove,BreakPalm};
    const int route = last ? f.route : 0;
    int damage = last ? end[route] : basic[f.chain];
    if (f.buff == Golden) damage = (damage*13+5)/10;
    return {damage,control[route],true,effect[route],0,f.chain};
}
Hit voltStrike(Fighter& f, const Fighter& o, int dx, int dy) {
    if (f.pose == Special) {
        if (f.connected || f.age < 5 || f.age > 18 || dx < 0 || dx > 118 || std::abs(dy) > 105) return {};
        f.connected = true;
        if (f.amped && o.pose != Block) f.repeat = 7;
        return {18,24,false,Special};
    }
    if (f.pose != Punch || !f.chain || f.connected || f.route == 3) return {};
    const int start = f.chain == 4 ? 6 : 3;
    if (f.age < start || f.age > start + 3) return {};
    constexpr int reach[] = {0,120,118,134,153};
    if (dx < 0 || dx > reach[f.chain] || std::abs(dy) > (f.route == 2 ? 145 : 92)) {
        if (f.buff == Overload && f.age == start) {
            f.connected = true;
            f.shots.push_back({f.x + 52*f.dir, f.dir, 4, f.chain == 4 ? 14 : 8});
        }
        return {};
    }
    f.connected = true;
    const int damage[] = {0,9,10,12,f.route == 2 ? 16 : 23};
    return {damage[f.chain], f.route == 1 ? 36 : f.route == 2 ? -15 : 0, true,
            f.route == 1 ? Punch : Idle, 0, f.chain};
}
Hit hammerContact(Fighter& f, const Fighter& o, int dx, int dy) {
    const int n = f.age;
    if (f.pose == Volley) {
        if ((n != 11 && n != 24) || std::abs(dx-121-f.y*106/100)>88 || o.y>90) return {};
        const bool launch = n == 24 && f.connected;
        if (n == 11) f.connected = true;
        return {n == 11 ? 10 : 14, launch ? -16 : 0, false, Volley};
    }
    if (f.pose == Orbit) {
        if (n%24 == 1 && std::abs(dx)<=177 && std::abs(dy)<124)
            return tagged({o.pose == Stunned ? 10 : 5, 0, false, Orbit},
                          o.pose == Stunned ? Impact::Critical : Impact::Periodic);
        return {};
    }
    if (f.connected || dx<0) return {};
    const auto& moves = heroes[2].moves;
    if ((f.pose == Special || f.pose == Secret) && n == 17 && dx<=moves[0].power && o.y<110) {
        f.connected = true;
        return {moves[0].damage, f.charged ? 90 : moves[0].control, false, Pulled, clampX(f.x+f.dir*(f.charged ? 124 : 104))};
    }
    if (f.pose == Burst && n == 15 && dx<=moves[1].power && o.y<90) {
        f.connected = true;
        return tagged({moves[1].damage*(o.pose == Stunned ? 2 : 1), 0, false, Burst},
                      o.pose == Stunned ? Impact::Critical : Impact::Skill);
    }
    const int start = f.chain == 4 ? 8 : 5;
    if (f.pose == Punch && n>=start && n<=start+4 && dx<=f.cragReach && std::abs(dy)<125) {
        f.connected = true;
        const int control = f.chain != 4 ? 0 : f.route == 1 ? 26 : f.route == 2 ? -15 : 32;
        return tagged({f.buff == Rage ? (f.chain == 4 ? 39 : 21) : (f.chain == 4 ? 22 : heroes[2].punch),
                       control, true, Punch, 0, f.chain, f.route, true},
                      f.buff == Rage ? Impact::Critical : Impact::Basic);
    }
    return {};
}
Hit contact(Fighter& f, const Fighter& other) {
    if (f.id == 7) return {};
    const int dx = (other.x - f.x) * f.dir;
    const int dy = other.y - f.y;
    const auto& hero = fighterSpec(f);
    if (f.id==10) return loomHit(f,other,dx,dy);
    if (f.id==9) return lingHit(f,other,dx,dy);
    if (f.id==8) return swordStrike(f,dx,dy);
    if (f.monkKit && f.pose != Kick && f.pose != Rising && f.pose != Sweep) return monkStrike(f,other,dx,dy);
    if (f.voltKit && (f.pose == Punch || f.pose == Special || f.pose == Burst || f.pose == Finisher))
        return voltStrike(f, other, dx, dy);
    if (f.cragReach && (f.pose == Punch || f.pose == Special || f.pose == Secret ||
                      f.pose == Burst || f.pose == Volley || f.pose == Orbit))
        return hammerContact(f, other, dx, dy);
    if (f.pose == Eclipse && f.age == eclipseHit && other.pose == Sealed)
        return tagged({80, 0, false, Eclipse}, Impact::Critical);
    if (f.jadeKit && f.pose == Punch) {
        const int start = f.chain == 4 ? 4 : 2;
        if (!f.chain || f.connected || f.age < start || f.age > start+3 || dx < 0 || dx > 146 ||
            std::abs(dy) >= (f.route == 3 ? 145 : 94)) return {};
        f.connected = true;
        return {jadeDamage[f.chain], 0, true, Punch, 0, f.chain, f.route, false, true};
    }
    // A projectile can land while the caster is punching. Preserve its source.
    if (f.id != 1 && f.orb >= 0 && std::abs(f.orb - other.x) < 42 && other.y < 80) {
        f.orb = -1;
        if (f.id == 0 && f.orbSlot == 1) return {10, trapTicks, false, Wheel};
        const auto& source = hero.moves[f.orbSlot];
        return tagged({f.orbDamage, source.control}, f.orbDamage > source.damage ?
                      Impact::Critical : f.orbSlot == 3 ? Impact::Ultimate : Impact::Skill);
    }
    if (f.connected) return {};
    if (f.pose == Dragon && f.age >= 4 && f.age <= 11 && dx >= 0 && dx <= 122 && dy >= -68 && dy <= 140) {
        f.connected = true;
        // A rooted caster still launches the target at the normal strike speed.
        return {30, f.vy ? -f.vy : f.age-18, false, Dragon, f.y};
    }
    const int index = slot(f.pose);
    int damage = 0, control = 0;
    if (index >= 0) {
        const auto& skill = hero.moves[index];
        if (f.age < 6 || f.age > 18) return {};
        if (skill.kind == Dash && dx >= 0 && dx <= 124 && other.y < 100)
            damage = skill.damage;
        if (skill.kind == Wave && std::abs(dx) <= skill.power && other.y < 125)
            damage = skill.damage;
        if (damage && f.jadeKit) {
            f.connected = true;
            return {damage, 0, false, f.pose, 0, 0, 0, false, true};
        }
        if (damage && f.id == 1 && index == 1) {
            f.connected = true;
            return {damage, skill.control, false, Burst};
        }
        control = skill.control;
    } else if (dx >= 0) {
        const int start = std::abs(f.chain)==4 ? 6 : 3;
        if (f.id == 1 && f.pose == Punch && f.chain && f.age >= start && f.age <= start+4 &&
            dx <= (f.route == 3 ? 155 : 130) && std::abs(dy) < (f.route == 2 ? 145 : 85)) {
            f.connected = true;
            const int lock = f.chain == 4 ? (f.route == 2 ? 32 : 24) : 0;
            return {frostDamage[f.chain], lock, true, Punch, 0, f.chain, f.route};
        }
        if (f.pose == Punch && f.age >= start && f.age <= start+4 && dx <= (f.id == 0 ? 118 : 108) && std::abs(dy) < 80) {
            if (f.chain && other.pose != Block) {
                f.connected = true;
                const int lock = f.chain == 4 ? 24 : f.chain == -4 ? 32 : 0;
                return {comboDamage[std::abs(f.chain)], lock, true, Punch, 0, f.chain};
            }
            damage = hero.punch;
        }
        const auto reach = [&](int base) { return f.cragReach == hammerReach ? hammerVariantReach : base; };
        if (f.pose == Kick && f.age >= 2 && f.age <= 16 && dx <= reach(125) && dy >= -145 && dy <= 70)
            damage = 14;
        if (f.pose == Rising && f.age >= 4 && f.age <= 13 && dx <= reach(105) && dy <= 150) {
            damage = 16;
            control = -11;
        }
        if (f.pose == Sweep && f.age >= 5 && f.age <= 12 && dx <= reach(139) && other.y < 28)
            damage = 13;
    }
    if (damage) f.connected = true;
    const int dealt = f.buff == Rage ? (damage*7+2)/4 : boost(f, damage);
    const auto impact = dealt > damage ? Impact::Critical : f.pose == Finisher ?
                        Impact::Ultimate : index >= 0 ? Impact::Skill : Impact::Basic;
    return tagged({dealt, control, f.pose == Punch}, impact);
}
void takeHit(Fighter& f, Hit hit, int away, int tick) {
    if (!hit.damage || !f.hp) return;
    f.hit = tick;
    f.impact = std::abs(hit.blow) == 4 ? Impact::Critical : hit.impact;
    if (hit.effect == BellBreak && f.pose == Block && f.buff != Rage) pose(f,Idle);
    if (hit.effect == BreakPalm && f.pose == Block && f.buff != Rage) {
        pose(f,Idle);
        hit.control = 30;
        hit.damage = (hit.damage+1)/2;
    }
    const bool bell = f.pose == Block && f.buff == Rage;
    f.blocked = f.pose == Block && (bell || hit.effect != Pulled || hit.control != 90);
    if (bell) { f.damage = f.blow = 0; return; }
    f.blow = f.blocked ? 0 : hit.blow;
    const int damage = f.buff == Armor ? (hit.damage + 1) / 2 : mitigated(f,hit.damage);
    f.damage = f.blocked ? std::max(1, (damage * 15 + 50) / 100) : damage;
    if (f.buff == Golden && hit.normal && !f.blocked) {
        f.hp = (std::max)(0,f.hp-f.damage);
        if (!f.hp) pose(f,Down);
        return;
    }
    if (hit.effect != Flurry && !singing(f) && f.land != 18 && hit.effect != Orbit && hit.effect != Pulled && hit.effect != Volley &&
        !(hit.normal && hit.crag && f.pose == Stunned) && f.buff != Armor && !bound(f.pose) && (f.blocked || (hit.effect != Wheel && hit.effect != Dragon)))
        f.x = clampX(f.x + away * (f.blocked ? 4 : hit.effect == Shove ? 92 : !hit.jade && !hit.crag && hit.route == 3 && hit.blow == 3 ? -32 : hit.blow ? 10 : 20));
    f.hp = std::max(0, f.hp - f.damage);
    if (!f.hp) { pose(f, Down); return; }
    if (singing(f) || f.land == 18 || hit.effect == Orbit || (f.blocked && !(hit.effect == Volley && hit.control && !f.resist))) return;
    // Post-control protection keeps the punch active. Do not erase its
    // route or let it deal the fallback damage of an unchained attack.
    f.pressure = 0;
    if (f.pose == Punch && f.resist > 48) return;
    f.chain = f.linkUntil = 0;
    // Follow-up hits still hurt, but cannot reset a stun or chain hard control.
    const bool pursuit = (hit.effect==Split && f.pose==Stunned) || !hit.crag && hit.route == (hit.jade ? 3 : 2) && f.pose == IceLift && hit.blow >= 3;
    if (f.pose==Split || f.buff == Armor || f.pose == Finisher || f.pose == Eclipse || (controlled(f.pose) && !pursuit)) return;
    if (hit.jade) {
        if (!f.resist && (hit.effect == Secret || (hit.route == 3 && (hit.blow == 2 || hit.blow == 3)))) {
            f.vy = hit.blow == 3 ? 5 : 10;
            f.lock = 23;
            pose(f, IceLift);
            f.age = 0;
        } else if (!f.resist && hit.blow == 4) {
            f.dir = -away;
            f.rage = (std::max)(0, f.rage - 15);
            f.lock = hit.route == 3 ? 27 : hit.route == 2 ? 22 : 14;
            f.resist = f.lock + rate;
            if (hit.route == 3) f.y = f.vy = 0;
            pose(f, hit.route == 3 ? Knocked : hit.route == 2 ? Reeling : Stunned);
        } else if (f.resist <= 48) {
            pose(f, Hurt);
            f.age = 0;
        }
        return;
    }
    if (hit.route == 2 && ((!hit.crag && hit.blow == 2) || hit.blow == 3) && !f.resist) {
        f.vy = hit.crag ? 8 : hit.blow == 2 ? 10 : 5;
        f.lock = 23;
        pose(f, IceLift);
        f.age = 0;
        return;
    }
    if (hit.control && !f.resist) {
        f.rage = std::max(0, f.rage - 15);
        if (hit.effect == ThrowPalm || hit.effect == FallPalm || hit.effect == BellBreak || hit.effect == Split) {
            f.y = f.vy = 0;
            f.lock = hit.control;
            pose(f,Knocked);
        } else if (hit.effect == Pulled) {
            f.y = f.vy = 0;
            f.destination = hit.position;
            f.lock = 16 + hit.control;
            pose(f, Pulled);
        } else if (hit.effect == Volley || (hit.crag && hit.route == 2)) {
            f.dir = -away;
            f.vy = -hit.control;
            f.lock = 36;
            pose(f, Launched);
        } else if (hit.crag) {
            f.dir = -away;
            f.lock = hit.control;
            if (hit.route == 3) f.y = f.vy = 0;
            pose(f, hit.route == 3 ? Knocked : Reeling);
        } else if (hit.effect == Punch || hit.effect == Burst) {
            f.dir = -away;
            f.lock = hit.control;
            const bool slam = hit.blow < 0 || hit.route == 2;
            if (slam || hit.route == 3) f.y = f.vy = 0;
            pose(f, hit.route == 3 ? Rooted : slam ? Knocked : Reeling);
        } else if (hit.effect == Wheel) {
            f.y = f.vy = 0;
            f.lock = trapTicks;
            pose(f, Trapped);
        } else if (hit.effect == Dragon) {
            // Travel with the fist, then fall under the same gravity without horizontal knockback.
            f.dir = -away;
            f.y = hit.position + 28;
            f.vy = -hit.control;
            f.lock = 0;
            for (int h = f.y, v = f.vy; h > 0; h += v--) ++f.lock;
            pose(f, Lifted);
        } else if (hit.control < 0) {
            f.dir = -away;
            f.vy = -hit.control;
            f.lock = 2 * f.vy + 3;
            pose(f, Launched);
        } else {
            f.lock = hit.control;
            pose(f, Stunned);
        }
        f.resist = f.lock + 60;
    } else if (f.resist <= 48) {
        pose(f, Hurt);
        f.age = 0;
    }
}
// Count resolved contacts (including projectiles), never held buttons or misses.
// Apply after both hits so fatigue cannot change a simultaneous block.
void pressureOnBlock(Fighter& attacker, const Fighter& target, int tick) {
    if (target.hit != tick || attacker.pose == Orbit ||
        (attacker.voltKit && target.impact == Impact::Periodic)) return;
    if (!target.blocked) { attacker.pressure = 0; return; }
    if (++attacker.pressure < pressureLimit) {
        attacker.pressureUntil = tick + pressureWindow;
        return;
    }
    attacker.pressure = attacker.buffered = 0;
    attacker.fatigue = fatigueTicks;
    // Exhaustion starts now. Let the blocking contact frame and recovery play.
    if (attacker.pose == Punch && std::abs(attacker.chain) == 4 && attacker.connected) return;
    if (!controlled(attacker.pose)) pose(attacker, Tired);
}
// An integer accumulator over five ticks gives exactly 20% travel even for
// slow heroes and retreat. Knockback and projectile speed are unaffected.
int travel(const Fighter& f, int speed, int tick) {
    if (f.gust || f.tether) return 0;
    if (!f.mark && !f.chill) {
        if (f.shock) return speed * 4 * (tick%10+1) / 10 - speed * 4 * (tick%10) / 10;
        if (f.buff == Overload && speed == 6) return tick%2 ? 7 : 8;
        if (f.jadeKit && speed == 10) return tick%5 ? 10 : 9;
        return speed;
    }
    return speed * (tick%5+1) / 5 - speed * (tick%5) / 5;
}
void flyPearl(Fighter& f) {
    if (f.returning) {
        const int speed = f.orbSlot == 2 ? 34 : 16;
        if (std::abs(f.orb-f.x) <= speed) { f.orb = -1; return; }
        f.orbDir = f.orb < f.x ? 1 : -1;
        f.orb += speed * f.orbDir;
        if (f.orbSlot == 2) f.orbY = std::min(78, f.orbY+12);
        return;
    }
    f.orb += heroes[1].moves[f.orbSlot].power * f.orbDir;
    if (f.orbSlot == 2) {
        f.orbY += f.orbVy--;
        if (f.orbY <= 14) {
            f.orbY = 14;
            f.touched = 0;
            if (f.bounces == static_cast<int>(rebounds.size())) f.returning = 1;
            else f.orbVy = rebounds[f.bounces++];
        }
    }
    if (f.orb <= 0 || f.orb >= 1000) {
        f.orb = std::clamp(f.orb, 0, 1000);
        f.returning = 1;
        f.touched = 0;
    }
}
// Persistent damage must not repeatedly interrupt inputs or trigger fatigue.
void pulseDamage(Fighter& o, int damage, int tick, Impact impact = Impact::Skill) {
    o.impact = impact;
    o.blocked = o.pose == Block;
    if (o.blocked && o.buff == Rage) damage = 0;
    if (o.buff == Armor) damage = (damage+1)/2;
    damage = mitigated(o,damage);
    if (o.blocked && damage) damage = std::max(1, (damage*15+50)/100);
    o.damage = damage;
    o.blow = 0;
    o.hit = tick;
    o.hp = std::max(0, o.hp-damage);
    if (!o.hp) pose(o, Down);
}
// State and hit timing mirror the offline and rollback simulation in rules.js.
void monkTick(Fighter& f) {
    if (f.buff == Golden) { f.zen = 3; f.fadeZen = 480; }
    else if (f.fadeZen && !--f.fadeZen && f.zen && --f.zen) f.fadeZen = 60;
    for (int* timer : {&f.perfect,&f.rest,&f.karma,&f.redirect,&f.cage,&f.palm})
        if (*timer) --*timer;
    if (f.bead >= 0) {
        f.bead += 20*f.beadDir;
        if (!--f.range || f.bead < 0 || f.bead > 1000) f.bead = -1;
    }
    if (f.mirrorX >= 0) {
        f.mirrorX += 21*f.mirrorDir;
        if (f.mirrorX < 0 || f.mirrorX > 1000) f.mirrorX = -1;
    }
}
void monkAction(Fighter& f, int keys, int back, bool air, int dx, int tick, bool fresh) {
    if ((keys & Skill) && !f.cool) {
        f.cool = 300;
        f.focus = !air && f.zen == 3;
        if (f.focus && f.buff != Golden) f.zen = f.fadeZen = 0;
        pose(f,air ? Dive : (keys & 3) == back ? Transfer : YieldPalm);
        if (air) { f.y = (std::max)(18,f.y); f.vy = 0; }
    } else if (!air && (keys & Alt) && !f.altCool) {
        f.altCool = 330;
        f.beadPower = f.zen == 3;
        if (f.beadPower && f.buff != Golden) f.zen = f.fadeZen = 0;
        pose(f,Burst);
    } else if (keys & Strike) {
        if (!air && f.karma && fresh) { f.karma = 0; pose(f,Karma); return; }
        const int next = f.chain && tick <= f.linkUntil ? f.chain+1 : 1;
        if (air || (next != 4 && (keys & (Up|Low)))) {
            pose(f,air ? Kick : (keys & Up) ? Rising : Sweep);
            return;
        }
        f.chain = next;
        f.linkUntil = 0;
        f.route = next == 4 ? ((keys & 3) == back ? 2 : 1) : 0;
        pose(f,next == 4 && fresh && f.route == 1 ? Gather : Punch);
    } else pose(f,air ? Air : dx && !f.gust ? Walk : Idle);
}
void monkMove(Fighter& f) {
    if (f.pose == Gather) {
        if (!(f.held & Strike) || f.age >= 36) {
            f.route = f.age >= 36 ? 4 : f.age >= 18 ? 3 : 1;
            pose(f,Punch);
        }
    } else if (f.pose == Burst && f.age == 8) {
        f.beadDir = f.dir;
        f.bead = f.x+f.dir*48;
        f.range = 25;
    } else if (f.pose == Dive && f.age >= 6 && f.y) {
        if (!f.gust) f.x += f.dir*13;
        f.vy = -18;
    }
}
bool guarding(const Fighter& f) {
    return f.monkKit && (f.pose == YieldPalm || f.pose == Transfer || (f.pose == Block && f.perfect));
}
void divert(Fighter& f, int damage, bool projectile) {
    f.redirect = 15;
    f.perfect = 0;
    if (f.pose == Block) {
        f.zen = (std::min)(3,f.zen+1);
        f.fadeZen = 480;
        f.rest = 72;
        f.karma = 30;
        f.borrow = (std::min)(35,12+damage*4/5);
    } else {
        pose(f,Riposte);
        if (projectile) {
            f.mirrorX = f.x+f.dir*54;
            f.mirrorDir = f.dir;
            f.mirrorDamage = damage;
        }
    }
}
void toss(Fighter& f,Fighter& o) {
    const int d = f.dir, mid = std::clamp((f.x+o.x)/2,101,899);
    f.x = mid+d*53;
    o.x = mid-d*53;
    f.dir = -d;
    o.dir = d;
}
bool parry(Fighter& f,Fighter& o,const Hit& hit,int tick) {
    if (!hit.damage || !guarding(f) || hit.effect == Eclipse) return false;
    const bool transfer = f.pose == Transfer, passive = f.pose == Block;
    divert(f,hit.damage,false);
    if (passive) return true;
    const int damage = transfer ? 20 : (std::min)(f.focus ? 50 : 40,15+hit.damage*3/5);
    if (!bound(o.pose) && !singing(o) && o.buff != Armor && !o.resist)
        o.x = clampX(f.x+f.dir*(std::min)(91,std::abs(o.x-f.x)));
    takeHit(o,tagged({damage,transfer || f.focus ? 48 : 36,false,transfer ? ThrowPalm : f.focus ? Idle : Shove},
                     Impact::Critical),f.dir,tick);
    if (transfer && o.pose == Knocked && !o.age) toss(f,o);
    return true;
}
void monkContacts(Fighter& f,Fighter& o,int tick) {
    if (!f.monkKit || !o.hp) return;
    if (f.palm == 13 && std::abs(o.x-f.palmX) <= 175)
        takeHit(o,tagged({f.palmPower,60,false,FallPalm},Impact::Ultimate),o.x >= f.palmX ? 1 : -1,tick);
    if (f.cage == 1) pulseDamage(o,f.beadPower ? 21 : 9,tick,f.beadPower ? Impact::Critical : Impact::Skill);
    for (bool bead : {true,false}) {
        int& x = bead ? f.bead : f.mirrorX;
        if (x < 0) continue;
        const int gap = std::abs(x-o.x);
        const bool orbit = o.pose == Orbit && gap <= 160;
        if (!orbit && (gap > 44 || o.y > 110)) continue;
        x = -1;
        if (orbit) {
            o.reflect = tick;
            if (!o.connected) { o.connected = true; pulseDamage(f,6,tick); }
            continue;
        }
        const bool exposed = o.pose != Block && o.buff != Armor && !singing(o) && o.land != 18 && !bound(o.pose);
        if (!bead) takeHit(o,{f.mirrorDamage},f.mirrorDir,tick);
        else {
            pulseDamage(o,16,tick);
            if (exposed && o.hp) {
                f.cage = f.beadPower ? 97 : 73;
                o.gust = (std::max)(o.gust,f.cage);
            }
        }
    }
}
// Gauntlets use fixed ticks. Copy projectiles into each rollback snapshot.
void voltTick(Fighter& f) {
    if (f.buff == Overload) { f.cells = 3; f.decay = 300; }
    else if (f.decay && !--f.decay && f.cells) { if (--f.cells) f.decay = 60; }
    if (f.rod) --f.rod;
    if (f.detonate) --f.detonate;
    if (f.parry) --f.parry;
    if (f.barrier && !--f.barrier) f.barrierX = 0;
    if (f.bolt) --f.bolt;
    if (f.repeat) --f.repeat;
    for (auto& s : f.shots) s.x += s.dir * (s.kind == 4 ? 24 : 21);
    f.shots.erase(std::remove_if(f.shots.begin(), f.shots.end(), [](const VoltShot& s) {
        return s.x < 0 || s.x > 1000;
    }), f.shots.end());
}
void voltAction(Fighter& f, int keys, int back, bool air, int dx, int tick) {
    if (!air && (((keys & Skill) && !f.cool) || ((keys & Alt) && !f.altCool))) {
        const bool first = (keys & Skill) && !f.cool;
        const int action = first ? ((keys & 3) == back ? Counter : Special) : (keys & Low) ? Stake : Burst;
        f.amped = f.cells == 3;
        if (f.amped && action == Counter) {
            f.barrierX = clampX(f.x+f.dir*92);
            f.barrier = 90;
        }
        if (f.amped && action != Stake && f.buff != Overload) f.cells = f.decay = 0;
        if (first) f.cool = fighterSpec(f).moves[0].cooldown;
        else f.altCool = fighterSpec(f).moves[1].cooldown;
        pose(f,action);
    } else if (keys & Strike) {
        const int next = f.chain && tick <= f.linkUntil ? f.chain+1 : 1;
        pose(f, air ? Kick : next == 4 ? Punch : (keys & Up) ? Rising : (keys & Low) ? Sweep : Punch);
        if (f.pose == Punch) {
            f.chain = next;
            f.linkUntil = 0;
            f.route = next != 4 ? 0 : (keys & Up) ? 2 : (keys & 3) == back ? 3 : 1;
        }
    } else pose(f,air ? Air : dx && !f.gust ? Walk : Idle);
}
void voltMove(Fighter& f) {
    const int n = f.age;
    if (f.pose == Counter && !f.gust && n <= 7) f.x -= f.dir*11;
    if (f.pose == Punch && f.route == 3) {
        if (n <= 8 && !f.gust) f.x -= f.dir*16;
        if (n == 6) {
            f.shots.push_back({f.x+f.dir*52,f.dir,3,18});
            f.connected = true;
        }
    }
    if (f.pose == Burst && n == 8) f.shots.push_back({f.x+f.dir*52,f.dir,f.amped ? 2 : 1,f.amped ? 29 : 17});
    if (f.pose == Stake && n == 8) { f.rodX = clampX(f.x+f.dir*191); f.rod = 240; }
    if (f.pose == Special && n >= 4 && n <= 17 && !f.connected && !f.gust) f.x += f.dir * (f.amped ? 25 : 17);
}
void interceptProjectiles(Fighter& f, Fighter& o) {
    if (f.monkKit ? !guarding(f) : !f.voltKit || (!f.barrier && f.pose != Counter)) return;
    const auto nearShield = [&](int x, int y = 72) {
        if (x < 0 || (f.monkKit && !guarding(f))) return false;
        if (f.barrier) return std::abs(x-f.barrierX) <= 22 && y <= 180;
        return (x-f.x)*f.dir >= -12 && (x-f.x)*f.dir <= 113 && y <= 155;
    };
    const auto incoming = [&](int dir) { return f.barrier || dir != f.dir; };
    const auto absorb = [&](int damage, int dir) {
        if (f.monkKit) { divert(f,damage,true); return; }
        f.parry = 12;
        if (f.barrier) f.shots.push_back({f.barrierX,-dir,5,damage});
        else { f.cells = (std::min)(3,f.cells+2); f.decay = 300; }
    };
    o.blades.erase(std::remove_if(o.blades.begin(),o.blades.end(),[&](const WaterBlade& b) {
        const int dir=b.vx==0?o.dir:b.vx>0?1:-1;
        if (b.age<0 || !nearShield(b.x,b.y) || !incoming(dir)) return false;
        absorb(7,dir);
        return true;
    }),o.blades.end());
    if (o.waveLeft && nearShield(o.waveX) && incoming(o.waveDir)) {
        absorb(52,o.waveDir); o.waveLeft=0;
    }
    if (o.monkKit) {
        if (nearShield(o.bead) && incoming(o.beadDir)) { absorb(16,o.beadDir); o.bead = -1; }
        if (nearShield(o.mirrorX) && incoming(o.mirrorDir)) {
            o.mirrorX = -1;
            if (f.monkKit) divert(f,o.mirrorDamage,false);
        }
    }
    if (nearShield(o.orb,o.id == 1 ? o.orbY : 72) && incoming(o.orbDir)) {
        absorb(o.orbDamage ? o.orbDamage : 10,o.orbDir);
        o.orb = -1;
    }
    if (o.jadeKit) for (auto& bird : o.birds) {
        if (nearShield(bird.x,bird.y) && (f.barrier || bird.age > 0)) {
            absorb(10,bird.age > 0 ? o.birdDir : o.x < bird.x ? -1 : 1);
            bird.x = -1;
        }
    }
    if (o.id == 7) {
        constexpr int damage[] = {0,6,6,7,11,8,24};
        o.waves.erase(std::remove_if(o.waves.begin(),o.waves.end(),[&](const SoundWave& w) {
            if (!nearShield(w.x) || !incoming(w.dir)) return false;
            absorb(damage[w.kind],w.dir);
            return true;
        }),o.waves.end());
    }
    if (o.voltKit) o.shots.erase(std::remove_if(o.shots.begin(),o.shots.end(),[&](const VoltShot& s) {
        if (!nearShield(s.x) || !incoming(s.dir)) return false;
        if (s.kind != 5) absorb(s.damage,s.dir);
        else if (f.monkKit) divert(f,s.damage,false);
        return true;
    }),o.shots.end());
}
void voltContacts(Fighter& f, Fighter& o, int tick) {
    if (!f.voltKit || !o.hp) return;
    if (f.repeat == 1 && std::abs(o.x-f.x) <= 175 && o.y < 132) pulseDamage(o,10,tick,Impact::Critical);
    if (f.bolt == 13 && std::abs(o.x-f.aim) <= 85) {
        const int damage = f.force * ((o.y > 0 || singing(o)) ? 2 : 1);
        takeHit(o,tagged({damage,-17},Impact::Ultimate),o.x >= f.aim ? 1 : -1,tick);
    }
    if (f.rod) {
        const int gap = std::abs(o.x-f.rodX);
        if (f.pose == Special && f.age >= 4 && f.age <= 18 && std::abs(f.x-f.rodX) <= 108) {
            f.rod = 0;
            f.detonate = 15;
            if (gap <= 154 && o.y < 138) takeHit(o,tagged({12,30},Impact::Critical),f.dir,tick);
        } else if (gap <= 120 && o.y < 106) {
            const bool exposed = o.pose != Block && o.buff != Armor && !singing(o) && o.land != 18;
            if (exposed) o.shock = 2;
            if (f.rod % 30 == 0) pulseDamage(o,3,tick,Impact::Periodic);
            if (f.rod == 240 && exposed && o.hp && !o.resist && !controlled(o.pose) &&
                o.pose != Finisher && o.pose != Eclipse) {
                o.chain = o.linkUntil = o.pressure = 0;
                o.lock = 30;
                o.resist = o.lock + rate;
                pose(o,Stunned);
            }
        }
    }
    f.shots.erase(std::remove_if(f.shots.begin(),f.shots.end(),[&](const VoltShot& s) {
        const int dx = std::abs(s.x-o.x);
        if (o.pose == Orbit && dx <= 160) {
            o.reflect = tick;
            if (!o.connected) { o.connected = true; pulseDamage(f,6,tick); }
            return true;
        }
        if (dx > (s.kind == 2 ? 62 : 43) || o.y > (s.kind == 2 ? 136 : 97)) return false;
        const bool fin = s.kind == 3;
        takeHit(o,tagged({s.damage,0,false,fin || s.kind == 2 ? Shove : Idle,0,fin ? 4 : 0},
                         s.kind == 2 ? Impact::Critical : s.kind == 4 ? Impact::Basic : Impact::Skill),s.dir,tick);
        if ((fin || s.kind == 4) && !o.blocked) f.rage = (std::min)(100,f.rage+20);
        return true;
    }),f.shots.end());
}
// The first interception deals a single counter pulse. Later shots still disappear.
void intercept(Fighter& f, Fighter& o, int tick) {
    if (f.pose==Orbit) {
        o.blades.erase(std::remove_if(o.blades.begin(),o.blades.end(),[&](const WaterBlade& b) {
            if (b.age<0 || std::abs(f.x-b.x)>160 || std::abs(b.y-f.y-70)>128) return false;
            f.reflect=tick;
            if (!f.connected) { f.connected=true; pulseDamage(o,6,tick); }
            return true;
        }),o.blades.end());
    }
    if (f.pose==Orbit && o.waveLeft && std::abs(f.x-o.waveX)<=160) {
        o.waveLeft=0; f.reflect=tick;
        if (!f.connected) { f.connected=true; pulseDamage(o,6,tick); }
    }
    if (f.pose != Orbit || o.orb<0 || std::abs(f.x-o.orb)>160 ||
        std::abs((o.id == 1 ? o.orbY : 75)-f.y-70)>128) return;
    o.orb = -1;
    f.reflect = tick;
    if (!f.connected) {
        f.connected = true;
        pulseDamage(o, 6, tick);
    }
}
// The two projectiles advance independently, even if the caster is
// interrupted during the six ticks between releases.
void flyBirds(Fighter& f) {
    for (int i=0; i<2; ++i) {
        auto& b = f.birds[i];
        if (b.x < 0) continue;
        if (b.age > 0) {
            b.x += 18*f.birdDir;
            b.y += (i ? -1 : 1)*(b.age <= 12 ? 2 : -2);
            if (++b.age > 26 || b.x <= 0 || b.x >= 1000) {
                b.x = std::clamp(b.x, 0, 1000);
                b.age = -1;
                b.hit = 0;
            }
        } else {
            const int dx = f.x-b.x, dy = f.y+72-b.y;
            const int len = (std::max)(std::abs(dx), std::abs(dy));
            if (len <= 23 || b.age <= -55) b.x = -1;
            else {
                b.x += 23*dx/len;
                b.y += 23*dy/len;
                --b.age;
            }
        }
    }
}
bool jadeContacts(Fighter& f, Fighter& o, int tick) {
    if (!f.jadeKit || !o.hp) return false;
    bool root = false;
    if (f.echo == 1) pulseDamage(o, 8, tick);
    for (auto& b : f.birds) {
        if (b.x < 0 || !o.hp) continue;
        if (o.pose == Orbit && std::abs(b.x-o.x) <= 160 && std::abs(b.y-o.y-70) <= 128) {
            b.x = -1;
            o.reflect = tick;
            if (!o.connected) {
                o.connected = true;
                pulseDamage(f, 6, tick);
            }
        } else if (!b.hit && std::abs(b.x-o.x) <= 44 && b.y >= o.y-12 && b.y <= o.y+120) {
            b.hit = 1;
            if (b.age > 0) pulseDamage(o, fighterSpec(f).moves[1].damage, tick);
            else if (o.pose != Block && o.buff != Armor && !singing(o) && o.land != 18) root = true;
        }
    }
    return root;
}
void cross(Fighter& f, Fighter& o, int tick = -1) {
    const int dir = f.x < o.x ? 1 : -1;
    const int x = clampX(o.x+dir*84);
    // At the wall, reserve the minimum body spacing for the normal only.
    // Never move an anchored target or push it during a dash recast.
    if (std::abs(x-o.x) < 64) {
        if (tick < 0 || bound(o.pose) || singing(o) || o.land == 18) return;
        o.x = x-dir*84;
    }
    if (tick >= 0) {
        f.crossFrom = f.x;
        f.crossTick = tick;
    }
    f.x = x;
    f.dir = -dir;
}
void swordAction(Fighter& f,int keys,int back,bool air,int dx,int tick) {
    if((keys&Skill)&&!f.cool){
      f.cool=240;f.originX=f.x;
      pose(f,f.wine?Special:Ghost);
      if(air&&!f.wine)f.vy=-8;
    }else if(!air&&(keys&Alt)&&(keys&Low)&&f.wine==2&&!f.leanCool){
      f.leanCool=heroes[8].moves[2].cooldown;pose(f,Lean);
    }else if(!air&&(keys&Alt)&&!(keys&Low)&&f.wine<2&&!f.altCool){
      f.altCool=heroes[8].moves[1].cooldown;pose(f,Drink);
    }else if(!air&&(keys&Strike)){
      f.chain=f.chain&&tick<=f.linkUntil&&f.chain<4?f.chain+1:1;
      if(f.chain==1)f.route=1;
      if(f.chain==2)f.route=(keys&Up)?2:f.wine&&(keys&back)?3:1;
      f.linkUntil=0;pose(f,Punch);
    }else pose(f,air?Air:dx&&!f.gust?Walk:Idle);
 }
void swordTick(Fighter& f,int facing,int tapped,int tick) {
    if(f.leanCool)--f.leanCool;
    if(f.wineLeft&&!--f.wineLeft){
      if(--f.wine)f.wineLeft=240;
    }
    if(f.pose==Drink&&f.age==33){
      f.wine++;f.wineLeft=f.wine==1?480:300;
      if(f.wine==2)f.altCool=15*rate;
    }
    if(f.waveLeft){
      f.waveX+=f.waveDir*18;
      if(f.waveX<0||f.waveX>1000)f.waveLeft=0;
      else f.waveLeft--;
    }
    if(f.pose==Finisher&&f.age==12){
      f.waveX=f.x+46*f.dir;f.waveDir=f.dir;f.waveLeft=28;
    }
    if(f.recut){
      if(f.pose> Air&&f.pose!=Ghost)f.recut=0;
      else if((tapped&Skill)&&!f.fatigue){
        pose(f,CrossCut);f.dir=facing;f.buffered=f.recut=0;
      }else f.recut--;
    }
    if(f.pose==Punch&&f.route==2&&f.chain==4&&f.connected&&f.y&&f.age>=10&&
       (f.buffered&Skill)&&tick<=f.expires&&!f.cool)pose(f,Air);
 }
// Positions are integral, velocity uses sixteenths. Aim once per release.
void flyBlades(Fighter& f, const Fighter& o) {
    if (f.id != 8) return;
    if (f.pose == Special && f.age == 6) {
        f.bladeMask = 0;
        f.blades.clear();
        const int spread=(std::min)(20,((std::min)(f.x,1000-f.x)-8)/3);
        for (int slot = 0; slot < 4; ++slot) {
            f.blades.push_back({slot, -12-9*slot, f.x+f.dir*(3-2*slot)*spread,
                                190+f.y+(slot == 1 || slot == 2 ? 19 : 0), 0, 0});
        }
        return;
    }
    for (auto& b : f.blades) {
        if (++b.age < 0) continue;
        if (!b.age) {
            const int dx=o.x-b.x, dy=o.y+76-b.y;
            const int frames=(std::max)(5, ((std::max)(std::abs(dx),std::abs(dy))+20)/21);
            b.vx=dx*16/frames;
            b.vy=dy*16/frames;
        } else {
            b.x+=b.vx*b.age/16-b.vx*(b.age-1)/16;
            b.y+=b.vy*b.age/16-b.vy*(b.age-1)/16;
        }
    }
    f.blades.erase(std::remove_if(f.blades.begin(),f.blades.end(),[](const WaterBlade& b) {
        return b.age>50 || b.x<0 || b.x>1000 || b.y<0 || b.y>420;
    }),f.blades.end());
}
void bladeContacts(Fighter& f, Fighter& o, int tick) {
    f.blades.erase(std::remove_if(f.blades.begin(),f.blades.end(),[&](const WaterBlade& b) {
        if (b.age<0 || std::abs(b.x-o.x)>32 || std::abs(b.y-o.y-76)>53) return false;
        const bool bonus=b.slot==3 && f.bladeMask==7 && o.pose!=Block;
        takeHit(o,swordHit(bonus?19:7,0,0,Idle,bonus?Impact::Critical:Impact::Skill),
                b.vx==0?f.dir:b.vx>0?1:-1,tick);
        if (!o.blocked) f.bladeMask|=1<<b.slot;
        f.bladeHit=tick;
        return true;
    }),f.blades.end());
}
void swordFollow(Fighter& f,Fighter& o,int tick) {
    if(f.id!=8||o.blocked||o.hit!=tick||!o.hp||!f.hp)return;
    if(f.pose==Punch&&f.route==2&&f.chain==4&&o.pose==Launched&&!f.gust)f.vy=13;
    if(f.pose==Moon){
      if(o.buff==Armor||singing(o)||o.pose==Finisher||o.pose==Split||o.pose==Eclipse||bound(o.pose))return;
      o.y=o.vy=0;o.lock=49;o.resist=0;pose(o,Stunned);o.age=0;
      pose(f,Split);
    }
    if(!f.gust&&(f.pose==Ghost||f.pose==Split||(f.pose==Punch&&f.route==3&&f.chain==3))){
      cross(f,o,tick);f.shadowTick=tick;
      if(f.pose==Ghost){f.recut=27;pose(f,Idle);}
    }
 }
bool evade(Fighter& f,const Fighter& o,const Hit& hit) {
    if(f.id!=8||f.pose!=Lean||f.age>=21||!hit.damage||hit.effect==Pulled||
       o.pose==Sweep||o.pose==Burst||o.pose==Finisher||o.pose==Split||o.pose==Wheel||
       (o.id==8&&o.route==2&&o.chain==3))return false;
    if(!hit.normal&&o.pose!=Special&&o.pose!=Kick&&o.pose!=Rising&&o.pose!=Ghost)return false;
    if(std::abs(f.x-o.x)>185)return false;
    f.dir=f.x<o.x?1:-1;pose(f,DrawBack);return true;
 }
void river(Fighter& f,Fighter& o,int tick){
    if(!f.waveLeft||std::abs(f.waveX-o.x)>52||o.y>145)return;
    f.waveLeft=0;
    takeHit(o,tagged({52,30,false,Shove},Impact::Ultimate),f.waveDir,tick);
}
void jadeFollow(Fighter& f, Fighter& o, Hit h, int tick) {
    if (!h.jade || !f.hp || !o.hp) return;
    if (!f.gust && h.effect == Special && f.pose == Special && !o.blocked && std::abs(clampX(o.x+f.dir*84)-o.x) >= 64) {
        f.slip = 29;
        f.buffered = 0;
    }
    if (h.effect == Secret && f.pose == Secret && o.pose == IceLift && !o.blocked) {
        f.chain = 2;
        f.route = 3;
        f.linkUntil = tick+22;
    }
    if (!h.normal) return;
    if (h.blow == 4 && !o.blocked && f.buff == Haste) f.echo = 6;
    if (f.pose != Punch || h.blow != 2) return;
    if (!f.gust && h.route == 2 && !o.blocked) cross(f,o,tick);
    if (h.route == 3 && (o.blocked || o.pose != IceLift)) f.linkUntil = 0;
}
void iceContacts(Fighter& f, Fighter& o, int tick) {
    if (f.id != 1 || !o.hp) return;
    const bool exposed = o.pose != Block && o.buff != Armor && !singing(o) && o.land != 18;
    if (f.orb >= 0 && !f.touched && std::abs(f.orb-o.x) <= 44 &&
        f.orbY >= o.y-12 && f.orbY <= o.y+116) {
        f.touched = 1;
        if (!f.returning) {
            pulseDamage(o, f.orbDamage, tick);
            if (!f.orbSlot) pressureOnBlock(f, o, tick);
        } else if (f.orbSlot == 0 && exposed) o.mark = 90;
    }
    if (f.pose == Finisher && f.age == 9) {
        f.storm = stormTicks;
        f.zone = o.x;
        f.iced = 0;
    }
    const auto& rain = heroes[1].moves[3];
    if (!f.storm || !o.hp || std::abs(o.x-f.zone) > rain.power) return;
    if (f.storm % stormInterval == 0) pulseDamage(o, rain.damage, tick, Impact::Periodic);
    if (!o.hp || !exposed) return;
    o.chill = 1;
    if (o.mark && !f.iced && !o.resist && !controlled(o.pose) && o.pose != Finisher && o.pose != Eclipse) {
        f.iced = 1;
        o.mark = o.y = o.vy = o.chain = o.linkUntil = 0;
        o.lock = 72;
        o.resist = o.lock + rate;
        pose(o, Frozen);
    }
}
void musicTick(Fighter& f) {
    if (f.ward) --f.ward;
    if (f.land) --f.land;
    if (f.echoLeft) --f.echoLeft;
    if (f.fieldLeft) --f.fieldLeft;
    if (f.markTicks && !--f.markTicks) f.stacks = 0;
    if (f.shotWait) --f.shotWait;
    auto& waves = f.waves;
    waves.erase(std::remove_if(waves.begin(), waves.end(), [](const SoundWave& w){
        return w.left <= 0 || w.x < 0 || w.x > 1000;
    }),waves.end());
    for (auto& w : waves) {
        int step = (std::min)(w.left,w.kind == 6 ? 24 : 21);
        w.x += w.dir*step;
        w.left -= step;
    }
}
void shoot(Fighter& f, int kind) {
    f.waves.push_back({f.x+40*f.dir,f.dir,kind,kind >= 5 ? 960 : 610});
}
void song(Fighter& f, int keys, int dir) {
    f.dir = dir;
    f.buffered = f.pressure = 0;
    f.y = (std::min)({54,(f.age+1)*5,(240-f.age)*6});
    if (f.age < 240) {
        if ((keys & (Low|Strike)) == (Low|Strike)) {
            if (++f.charge < 48) return;
            shoot(f,6);
        } else {
            f.charge = 0;
            if ((keys & Strike) && !f.shotWait) {
                shoot(f,5);
                f.shotWait = 30;
            }
            return;
        }
    }
    f.charge = f.shotWait = f.y = f.vy = 0;
    f.land = 18;
    pose(f,Idle);
}
void musicAction(Fighter& f, int keys, int back, bool air, int dx, int tick) {
    const auto& hero = heroes[7];
    if (!air && (keys & Skill) && !f.cool) {
        f.cool = hero.moves[0].cooldown;
        f.ward = 60;
        f.echoX = 0;
        pose(f,Special);
        if ((keys & back) && !f.gust) {
            f.echoX = clampX(f.x-dx*travel(f,hero.speed,tick));
            f.echoLeft = 31;
            f.x = f.echoX-128*f.dir;
        }
    } else if (!air && (keys & Alt) && !f.altCool) {
        f.altCool = hero.moves[1].cooldown;
        f.offense = !!(keys & Low);
        f.fieldX = clampX(f.x);
        f.fieldLeft = 120;
        pose(f,f.offense ? Secret : Burst);
    } else if (!air && (keys & Strike)) {
        f.phrase = tick <= f.phraseUntil ? f.phrase%4+1 : 1;
        f.phraseUntil = tick+hero.tempo+linkWindow;
        pose(f,Punch);
        shoot(f,f.phrase);
    } else pose(f,air ? Air : dx && !f.gust ? Walk : Idle);
}
// A wave keeps its launch type across landing and rollback. Only strums
// (1..4) can build fatigue. 5 = salvo, 6 = phoenix, 7 = skill, 8 = field, 0 = landing.
void musicHit(Fighter& f, Fighter& o, int tick, int kind, int damage, int push = 0) {
    if (!o.hp) return;
    const bool normal = kind >= 1 && kind <= 4, solo = kind == 5, phoenix = kind == 6;
    const bool guard = o.pose == Block, bell = guard && o.buff == Rage;
    const bool immune = bell || o.buff == Armor || o.pose == Finisher || o.pose == Eclipse || o.land == 18;
    int stun = 0;
    const bool empowered = kind == 4 || (phoenix && f.stacks > 0);
    if (phoenix && !bell) {
        damage += 5*f.stacks;
        f.stacks = f.markTicks = 0;
    } else if (kind && !bell && (!guard || solo)) {
        f.markTicks = 120;
        if (++f.stacks == 4) {
            f.stacks = f.markTicks = 0;
            stun = solo ? 60 : 30;
            if (guard) damage = (std::max)(1,(damage*15+50)/100);
            damage += solo && !guard ? 16 : 10;
        }
    }
    if (guard && stun) pose(o,Idle);
    const int previous = o.hit == tick ? o.damage : 0;
    const auto impact = empowered || stun ? Impact::Critical : normal ? Impact::Basic :
                        solo || phoenix || !kind ? Impact::Ultimate :
                        kind == 8 ? Impact::Periodic : Impact::Skill;
    pulseDamage(o,damage,tick,previous ? (std::max)(o.impact,impact) : impact);
    o.damage += previous;
    if (normal && !singing(f) && f.land != 18) {
        if (!guard) f.rage = (std::min)(100,f.rage+20);
        if (f.pose == Punch) f.connected = true;
        pressureOnBlock(f,o,tick);
    }
    if (!o.hp || immune || bound(o.pose)) return;
    int away = o.x >= f.x ? 1 : -1;
    if (push) o.x = clampX(o.x+away*(guard ? 32 : push));
    if (stun && (!controlled(o.pose) || o.pose == Stunned)) {
        o.chain = o.linkUntil = o.y = o.vy = 0;
        o.lock = stun;
        o.resist = stun+60;
        pose(o,Stunned);
        o.age = 0;
    } else if (!guard && !controlled(o.pose)) {
        if (phoenix) {
            o.dir = -away;
            o.lock = 27;
            o.vy = 12;
            o.resist = 87;
            pose(o,Launched);
        } else if (push) {
            pose(o,Hurt);
            o.age = 0;
        }
    }
}
void musicContacts(Fighter& f, Fighter& o, int tick) {
    if (f.id != 7) return;
    auto nearTarget = [&](int x, int r) { return std::abs(o.x-x) <= r && o.y < 125; };
    const bool landing = f.land == 18 && nearTarget(f.x,165);
    if (f.ward == 60 && !f.echoLeft && nearTarget(f.x,155)) musicHit(f,o,tick,7,12,112);
    if (f.echoLeft == 1 && nearTarget(f.echoX,140)) musicHit(f,o,tick,7,12);
    if (f.fieldLeft && (f.fieldLeft-1)%15 == 0) {
        int n = (120-f.fieldLeft)/15;
        if (f.offense) {
            if (n%2 && nearTarget(f.fieldX,155)) musicHit(f,o,tick,8,5);
        } else {
            if (f.hp && std::abs(f.x-f.fieldX) <= 155 && f.y < 125) f.hp = (std::min)(fighterSpec(f).hp,f.hp+3);
            if (o.hp && nearTarget(f.fieldX,155)) o.hp = (std::min)(fighterSpec(o).hp,o.hp+1+n%2);
        }
    }
    constexpr int damage[] = {0,6,6,7,11,8,24};
    for (auto it = f.waves.begin(); it != f.waves.end();) {
        if (o.pose == Orbit && std::abs(it->x-o.x) <= 160) {
            o.reflect = tick;
            if (!o.connected) {
                o.connected = true;
                pulseDamage(f,6,tick);
            }
        } else if (std::abs(it->x-o.x) <= (it->kind == 6 ? 82 : 40) && o.y < (it->kind == 6 ? 145 : 90)) {
            musicHit(f,o,tick,it->kind,damage[it->kind]);
        } else {
            ++it;
            continue;
        }
        it = f.waves.erase(it);
    }
    // Resolve a point-blank phoenix before the shock moves its target.
    if (landing) musicHit(f,o,tick,0,12,112);
}
void burn(Fighter& f, int tick) {
    if (f.pose != Trapped || !f.age || f.age % 15) return;
    f.impact = Impact::Periodic;
    f.damage = mitigated(f,3);
    f.hp = (std::max)(0, f.hp - f.damage);
    f.hit = tick;
    f.blow = 0;
    f.blocked = false;
    if (!f.hp) pose(f, Down);
}
void ignite(Fighter& f, Fighter& target, int facing) {
    if (f.id || target.pose != Trapped || !(f.pressed & Ultimate) || !canUlt(f,true)) return;
    f.dir = facing;
    f.rage = f.buffered = 0;
    pose(f, Eclipse);
    pose(target, Sealed);
    target.lock = eclipseHit + 6;
    target.resist = std::max(target.resist, target.lock + rate);
}
}

Match::Match(int first, int second, std::uint32_t seed, HammerKit hammers, bool jade, bool volt, bool monk)
    : hammerKit(hammers), enableJade(jade), enableVolt(volt), enableMonk(monk), strikeSeed(seed ? seed : (std::random_device{}() | 1u)) {
    resetRound(first, second);
}

void Match::resetRound(int first, int second) {
    fighters = {};
    fighters[0].id = std::clamp(first, 0, fighterCount-1);
    fighters[0].x = 265;
    fighters[1].id = std::clamp(second, 0, fighterCount-1);
    fighters[1].x = 735;
    fighters[1].dir = -1;
    for (auto& f : fighters) {
        f.monkKit = f.id == 5 && enableMonk;
        f.hp = fighterSpec(f).hp;
        f.jadeKit = f.id == 3 && enableJade;
        f.voltKit = f.id == 4 && enableVolt;
        if (f.id == 2 && hammerKit != HammerKit::Off)
            f.cragReach = hammerKit == HammerKit::Aligned ? hammerReach : 145;
    }
    roundTick = nextRound = 0;
    roundWinner = -2;
}

void Match::input(int seat, int keys, int sequence) {
    if (over() || roundWinner != -2) return;
    auto& f = fighters[seat];
    int tapped = keys & ~f.held;
    if (!readyUltimate(f, fighters[1-seat])) tapped &= ~Ultimate;
    const int facing = f.x <= fighters[1-seat].x ? 1 : -1;
    const int back = facing > 0 ? Left : Right, forward = facing > 0 ? Right : Left;
    if (!f.id && roundTick >= countdown && ((keys & 3) == back || (f.held & 3) == back))
        f.reversal = facing * (tick + reversalTicks);
    f.pressed |= tapped;
    // Preserve the modifier if the stick returns to neutral in this same tick.
    if (f.id == 8 && (tapped & Ultimate)) f.pressed |= keys & Low;
    constexpr int attacks = Jump | Strike | Skill | Alt;
    if (tapped & attacks) {
        f.buffered = keys & (attacks | Up | Low | (f.jadeKit || f.voltKit || f.monkKit || f.id >= 7 ? 3 : 0));
        if (f.id == 7 && !(tapped & Strike)) f.buffered &= ~Strike;
        if (f.id==8) f.buffered &= ~((Alt|Skill)&~tapped);
        if (f.jadeKit && !(tapped & Skill)) f.buffered &= ~Skill;
        // Only server-observed direction edges can set this internal flag.
        if ((tapped & Alt) && (keys & 3) == forward && f.reversal * facing >= tick && f.reversal)
            f.buffered |= wheelBuffer;
        f.reversal = 0;
        f.expires = tick + 7;
    }
    f.held = keys;
    f.lastInput = tick;
    // Echo only. The authenticated seat and server clock determine gameplay.
    f.ack = sequence;
}

void Match::move(Fighter& f, int facing) {
    const auto& hero = fighterSpec(f);
    ++f.age;
    if (f.blow && tick-f.hit > 32) f.blow = 0;
    if (tick-f.hit >= 47) f.impact = Impact::Basic;
    if (tick > f.pressureUntil) f.pressure = 0;
    if (f.fatigue) --f.fatigue;
    if (f.cool) --f.cool;
    if (f.altCool) --f.altCool;
    if (f.resist) --f.resist;
    if (f.buffLeft) {
        --f.buffLeft;
        if (f.buff == Regen && !(f.buffLeft % 30)) f.hp = std::min(hero.hp, f.hp + 5);
        if (!f.buffLeft) f.buff = 0;
    }
    // Input loss stops active actions, but a resumed hold is not a new press.
    const bool stale = tick - f.lastInput > 24;
    if (stale) f.held &= f.id == 7 ? Strike : 0;
    int keys = (stale ? 0 : f.held & ~Ultimate) | f.pressed;
    const int tapped = f.pressed;
    f.pressed = 0;
    if (f.shock) --f.shock;
    if (f.id == 8) swordTick(f,facing,tapped,tick);
    if (f.monkKit) monkTick(f);
    if (f.voltKit) voltTick(f);
    if (f.id == 7) musicTick(f);
    if (f.jadeKit) {
        if (f.crossTick >= 0 && (!f.chain || f.route != 2 || tick-f.crossTick > 2*linkWindow))
            f.crossFrom = f.crossTick = -1;
        flyBirds(f);
        if (f.echo) --f.echo;
        if (f.slip > 0) {
            if (f.gust || (f.pose != Special && f.pose > Block)) f.slip = 0;
            else if ((f.buffered & Skill) && tick <= f.expires && !f.fatigue) {
                f.slip = -8;
                f.buffered = 0;
                pose(f, Special);
                f.age = 12;
                f.connected = true;
                return;
            } else --f.slip;
        } else if (f.slip < 0) ++f.slip;
    }
    if (f.storm) --f.storm;
    if (f.id == 1 && f.orb >= 0) flyPearl(f);
    else if (f.orb >= 0) {
        const int speed = !f.id && f.orbSlot == 1 ? wheelSpeed : hero.moves[f.orbSlot].power;
        f.orb += speed * f.orbDir;
        if (f.orb < 0 || f.orb > 1000) f.orb = -1;
    }
    if (f.pose == Pulled) {
        f.x += (f.destination-f.x)/(17-f.age);
        if (f.age == 16) { f.lock -= 16; pose(f, Stunned); }
    }
    if (!singing(f) && duration(f) && f.age >= duration(f)) pose(f, Idle);
    // An incoming hit can change the pose, but never shorten exhaustion.
    if (singing(f)) song(f,keys,facing);
    else if (f.fatigue) {
        f.buffered = 0;
        if (!duration(f)) pose(f, Tired);
    } else if ((keys & Ultimate) && canUlt(f) && f.buff == Golden && (keys & Low)) {
        f.palmPower = 40+4*((f.buffLeft+59)/60);
        f.palm = 49;
        f.buff = f.buffLeft = f.zen = f.fadeZen = f.buffered = 0;
        f.dir = facing;
        pose(f,Heaven);
    } else if ((keys & Ultimate) && canUlt(f) && f.voltKit && f.buff == Overload && (keys & Low)) {
        f.force = 35+f.buffLeft/20;
        f.bolt = 37;
        f.buff = f.buffLeft = f.cells = f.decay = f.buffered = 0;
        f.dir = facing;
        pose(f, Judgment);
    } else if (f.id==8 && (keys & Ultimate) && canUlt(f)) {
      if(!(keys&Low)||f.wine==2){
        f.dir=facing;f.rage=f.buffered=0;f.originX=f.x;
        if(keys&Low){f.wine=f.wineLeft=0;pose(f,Moon);}
        else pose(f,Finisher);
      }
    } else if ((keys & Ultimate) && canUlt(f) && f.buff != Golden && f.buff != Overload) {
        f.dir = facing;
        f.buffered = f.rage = 0;
        pose(f, Finisher);
        if (f.id==9) chargeBells(f);
        if (f.id == 7) song(f,keys,facing);
        const auto& ult = hero.moves[3];
        if (f.monkKit) { f.buff = Golden; f.buffLeft = 360; f.zen = 3; f.fadeZen = 480; }
        if (f.voltKit) { f.buff = Overload; f.buffLeft = 360; f.cells = 3; f.decay = 300; }
        if (ult.kind == Rage || (ult.kind >= Armor && ult.kind <= Regen)) {
            f.buff = ult.kind;
            f.buffLeft = ult.power;
        }
    } else if (!duration(f)) {
        // Only a fresh, buffered press can strum outside the ultimate.
        if (f.id==8) keys &= ~Alt;
        if (f.id == 7) keys &= ~Strike;
        const bool fresh = tick <= f.expires && (f.buffered & Strike);
        if (f.buffered && tick <= f.expires)
            keys = (keys & ~(Up | Low | (f.jadeKit || f.voltKit || f.monkKit || f.id >= 7 ? 3 : 0))) | f.buffered;
        f.buffered = 0;
        // A returning swallow suppresses movement, not combat inputs.
        if (f.gust || f.tether) keys &= ~Jump;
        f.dir = facing;
        const int back = facing > 0 ? Left : Right;
        // Old clients send bit 4. Treat it as a retreat, too.
        if (!f.y && (keys == back || keys == LegacyGuard)) {
            if (f.monkKit && !f.rest && (tapped & (back|LegacyGuard))) f.perfect = f.buff == Golden ? 24 : 15;
            pose(f, Block);
            f.x -= facing * travel(f, std::max(1, hero.speed / 3), tick);
        } else {
            if (!f.y && (keys & Jump)) f.vy = 16;
            const bool air = f.y || f.vy;
            const int dx = ((keys & Right) != 0) - ((keys & Left) != 0);
            f.x += dx * travel(f, hero.speed + (f.buff == Haste ? 3 : 0), tick);
            const int action = f.jadeKit ? ((keys & Skill) ? 0 : (keys & Alt) ? ((keys & Low) ? 2 : 1) : -1)
                                         : (keys & Skill) ? ((keys & Low) ? 2 : 0) : (keys & Alt) ? 1 : -1;
            // Direction selects the move. Its button owns the timer and duration.
            const int button = action == 1 || (f.jadeKit && action == 2) ? 1 : 0;
            int& cool = button == 1 ? f.altCool : f.cool;
            const bool wheel = !f.id && action == 1 && (keys & wheelBuffer);
            if (f.id==10) loomAction(f,keys,air,dx,tick);
            else if (f.id==9) lingAction(f,keys,air,dx,tick);
            else if (f.id==8) swordAction(f,keys,back,air,dx,tick);
            else if (f.monkKit) monkAction(f,keys,back,air,dx,tick,fresh);
            else if (f.voltKit) voltAction(f,keys,back,air,dx,tick);
            else if (f.id == 7) musicAction(f,keys,back,air,dx,tick);
            else if (f.cragReach && action == 1 && !f.altCool) {
                pose(f, f.buff == Rage ? Orbit : air ? Volley : Burst);
                if (f.pose == Volley) { f.y = std::max(16, f.y); f.vy = 0; }
                f.altCool = hero.moves[1].cooldown;
            } else if (!air && action >= 0 && !cool && (f.orb < 0 || (!wheel && hero.moves[action].kind != Bolt))) {
                if (wheel) pose(f, Wheel);
                else if (!f.id && action == 0 && (keys & Up)) pose(f, Dragon);
                else pose(f, action == 2 ? Secret : action == 1 ? Burst : Special);
                if (f.cragReach) f.charged = f.buff == Rage;
                if (f.jadeKit) f.chain = f.linkUntil = f.slip = 0;
                cool = hero.moves[button].cooldown;
            } else if (keys & Strike) {
                const bool chase = f.jadeKit && f.route == 3 && f.chain == 3 && tick <= f.linkUntil;
                pose(f, chase ? Punch : air ? Kick : (keys & Up) && !f.jadeKit ? Rising : (keys & Low) ? Sweep : Punch);
                if (f.jadeKit && f.pose == Punch) {
                    f.slip = 0;
                    if (f.chain && tick <= f.linkUntil) ++f.chain;
                    else {
                        f.crossFrom = f.crossTick = -1;
                        f.chain = 1;
                        f.route = (keys & Up) ? 3 : dx == facing ? 2 : 1;
                    }
                    f.linkUntil = 0;
                    if (!f.gust && f.route == 3 && f.chain == 3) f.vy = 9;
                    if (f.route == 3 && f.chain == 4 && f.y) f.vy = -9;
                }
                if ((f.id <= 1 || f.cragReach) && f.pose == Punch) {
                    if (tick <= f.linkUntil) f.chain += f.chain > 0 ? 1 : -1;
                    else openString(f, strikeSeed);
                    f.linkUntil = 0;
                }
            } else pose(f, air ? Air : dx && !f.gust ? Walk : Idle);
        }
    } else if (f.id==8 && (f.pose==Ghost || f.pose==Moon)) {
      if(!f.gust&&!f.connected&&f.age>=4&&f.age<=15){
        // 12 steps + blade reach = 483, covering the opening gap of 470.
        f.x+=f.dir*(f.pose==Moon?28:18);
      }
    } else if (f.monkKit && (f.pose == Burst || f.pose == Dive || f.pose == Gather)) {
        monkMove(f);
    } else if (f.voltKit && (f.pose == Special || f.pose == Burst || f.pose == Counter ||
                             f.pose == Stake || (f.pose == Punch && f.route == 3))) {
        voltMove(f);
    } else if (f.pose == Orbit) {
        const int axis = ((keys & Right) != 0) - ((keys & Left) != 0);
        f.x += axis * travel(f, 2, tick);
    } else if (f.id != 10 && !f.gust && f.pose == Punch && std::abs(f.chain)>1 && f.age<=3) {
        // Follow the launch even at the outer edge of the whirlwind.
        f.x += (f.jadeKit && f.route == 3 && f.chain == 3 ? 14 : 4) * f.dir;
    } else if (f.pose == Reeling && f.age>=6 && f.age<16) {
        f.x -= (16-f.age)*f.dir;
    } else if (!f.gust && f.pose == Dragon) {
        if (f.age == 4) f.vy = 15;
        if (f.age <= 7 && !f.connected) f.x += 5 * f.dir;
    } else if (f.pose == Wheel && f.age == 9) {
        f.orbSlot = 1;
        f.orbDir = f.dir;
        f.orb = f.x + 50 * f.dir;
        f.orbDamage = 10;
    } else if (f.id != 10 && !f.gust && f.pose == Kick) {
        f.x += 4 * f.dir;
    } else if (f.pose == Launched && f.age < 12) {
        f.x -= 5 * f.dir;
    } else if (slot(f.pose) >= 0) {
        const auto& skill = hero.moves[slot(f.pose)];
        if (!f.gust && skill.kind == Dash && f.age >= 4 && f.age <= 17 && !f.connected)
            f.x += skill.power * f.dir;
        if (f.jadeKit && f.pose == Burst) {
            if (f.age == 7) {
                f.birdDir = f.dir;
                f.birds[0] = {clampX(f.x+f.dir*49),89,1,0};
            }
            if (f.age == 13) f.birds[1] = {clampX(f.x+f.dir*49),49,1,0};
        } else if (skill.kind == Bolt && f.age == 9) {
            f.orbSlot = slot(f.pose);
            f.orbDir = f.dir;
            f.orb = f.x + 50 * f.dir;
            f.orbDamage = boost(f, skill.damage);
            if (f.id == 1) {
                f.orbY = f.orbSlot ? 68 : 78;
                f.orbVy = f.orbSlot ? -7 : 0;
                f.bounces = f.touched = f.returning = 0;
            }
        }
    }
    if (f.mark) --f.mark;
    if (f.chill) --f.chill;
    const bool chasing = f.jadeKit && f.route == 3 && (f.pose == Secret || (f.pose == Air && f.chain == 3));
    // Holding forward becomes retreat after the side exchange. Keep the
    // original link deadline for a player tapping rather than holding Strike.
    const bool turned = f.pose == Block && (f.id==8 || (f.crossTick >= 0 && f.route == 2) || ((f.voltKit || f.monkKit) && f.chain == 3));
    if (f.monkKit && f.pose != Block) f.perfect = 0;
    if (f.chain && f.pose != Punch && f.pose != Gather && ((f.pose > Walk && !chasing && !turned) || tick > f.linkUntil))
        f.chain = f.linkUntil = 0;
    if(f.id==10)loomMove(f);
    if(f.id==9||f.tether||f.pose==Suspended)bellMove(f);
    f.x = clampX(f.x);
    if (f.pose!=Suspended && f.pose!=Petals && f.pose!=Plunge && !singing(f) && f.pose != Volley && (f.vy || f.y)) {
        f.y = std::max(0, f.y + f.vy);
        f.vy = f.y ? f.vy - 1 : 0;
    }
}

void Match::step() {
    if (over()) return;
    ++tick;
    if (roundWinner != -2) {
        if (tick >= nextRound) resetRound(fighters[0].id, fighters[1].id);
        return;
    }
    if (++roundTick <= countdown) {
        for (auto& f : fighters) f.pressed = f.buffered = 0;
        return;
    }
    auto& a = fighters[0];
    auto& b = fighters[1];
    int facing = a.x <= b.x ? 1 : -1;
    // Convert the trap before either seat advances, including its final tick.
    ignite(a,b,facing);
    ignite(b,a,-facing);
    const bool linkedA = linkCapture(a,b,facing), linkedB = linkCapture(b,a,-facing);
    move(a, facing);
    move(b, -facing);
    if ((a.pose == Exchange && a.age == 6) || (b.pose == Exchange && b.age == 6)) {
        facing = a.x <= b.x ? 1 : -1;
        if (a.pose == Exchange) a.dir = facing;
        if (b.pose == Exchange) b.dir = -facing;
    }
    if (a.slip == -8 || b.slip == -8) {
        if (a.slip == -8 && b.slip == -8) {
            std::swap(a.x,b.x);
            a.dir = -facing;
            b.dir = facing;
        } else if (a.slip == -8) cross(a,b);
        else cross(b,a);
        facing = a.x <= b.x ? 1 : -1;
    }
    flyBlades(a,b); flyBlades(b,a);
    interceptProjectiles(a,b); interceptProjectiles(b,a);
    const bool rootB = jadeContacts(a,b,tick);
    const bool rootA = jadeContacts(b,a,tick);
    if (a.y < 85 && b.y < 85 && std::abs(a.x-b.x) < 64) {
        const int mid = std::clamp((a.x+b.x)/2, 80, 920);
        if (bound(a.pose) || singing(a)) b.x = clampX(a.x + facing*64);
        else if (bound(b.pose) || singing(b)) a.x = clampX(b.x - facing*64);
        else { a.x = mid - facing*32; b.x = mid + facing*32; }
    }
    // Resolve both contacts before applying either hit, allowing a double KO.
    intercept(a,b,tick);
    intercept(b,a,tick);
    musicContacts(a,b,tick);
    musicContacts(b,a,tick);
    iceContacts(a,b,tick);
    iceContacts(b,a,tick);
    if (a.bolt == 37) a.aim = b.x;
    if (b.bolt == 37) b.aim = a.x;
    if (a.palm == 49) a.palmX = b.x;
    if (b.palm == 49) b.palmX = a.x;
    monkContacts(a,b,tick); monkContacts(b,a,tick);
    voltContacts(a,b,tick); voltContacts(b,a,tick);
    bladeContacts(a,b,tick); bladeContacts(b,a,tick);
    river(a,b,tick);river(b,a,tick);
    Hit hits[] = {linkedB ? swordHit(6,0,0,Orbit,Impact::Ultimate) : contact(b,a),
                  linkedA ? swordHit(6,0,0,Orbit,Impact::Ultimate) : contact(a,b)};
    if (evade(a,b,hits[0])) hits[0]={};
    if (evade(b,a,hits[1])) hits[1]={};
    if (parry(a,b,hits[0],tick)) hits[0] = {};
    if (parry(b,a,hits[1],tick)) hits[1] = {};
    // Award both gains before either loss to keep simultaneous hits symmetric.
    for (int i=0; i<2; ++i) {
        auto& attacker = fighters[1-i];
        if (hits[i].damage && hits[i].normal) {
            // A guarded punch advances the string without granting rage or hit effects.
            if (fighters[i].pose != Block) attacker.rage = std::min(100, attacker.rage + 20);
            if (attacker.voltKit && fighters[i].pose != Block) {
                attacker.cells = (std::min)(3,attacker.cells+1);
                attacker.decay = 300;
            }
            if (attacker.chain && std::abs(attacker.chain) < 4) attacker.linkUntil = tick + linkWindow;
        }
    }
    burn(a,tick);
    burn(b,tick);
    for (int i=0; i<2; ++i) {
        auto& target = fighters[i];
        const int previous = hits[i].damage && target.hit == tick ? target.damage : 0;
        takeHit(target, hits[i], i ? facing : -facing, tick);
        auto& attacker = fighters[1-i];
        if (previous && (attacker.voltKit || attacker.monkKit)) target.damage += previous;
        if (hits[i].effect == ThrowPalm && target.pose == Knocked && !target.age) toss(attacker,target);
    }
    if (hits[1].damage) swordFollow(a,b,tick);
    if (hits[0].damage) swordFollow(b,a,tick);
    if (a.hit == tick || b.hit == tick) {
        for (auto& p : fighters) if (p.monkKit && p.zen) p.fadeZen = 480;
        if (a.voltKit && a.cells) a.decay = 300;
        if (b.voltKit && b.cells) b.decay = 300;
    }
    loomFollow(a,b,hits[1]);loomFollow(b,a,hits[0]);
    lingFollow(a,b,hits[1]);lingFollow(b,a,hits[0]);
    jadeFollow(a,b,hits[1],tick);
    jadeFollow(b,a,hits[0],tick);
    // Contacts occur after movement. Each return refreshes the next 30
    // movement steps, without extending the duration additively.
    a.gust = rootA ? rate/2 : (std::max)(0,a.gust-1);
    b.gust = rootB ? rate/2 : (std::max)(0,b.gust-1);
    // Two simultaneous hooks converge without crossing or favouring seat zero.
    if (a.pose == Pulled && b.pose == Pulled && !a.age && !b.age) {
        const int half = (a.charged || b.charged) ? 62 : 52;
        const int mid = std::clamp((a.x+b.x)/2, 48+half, 952-half);
        a.destination = mid - facing*half;
        b.destination = mid + facing*half;
    }
    if (a.hp && b.hp && roundTick < endTick) {
        if (a.id != 7 && (a.id != 1 || hits[1].damage)) pressureOnBlock(a, b, tick);
        if (b.id != 7 && (b.id != 1 || hits[0].damage)) pressureOnBlock(b, a, tick);
        return;
    }
    const int balance = a.hp * fighterSpec(b).hp - b.hp * fighterSpec(a).hp;
    roundWinner = !balance ? -1 : balance > 0 ? 0 : 1;
    if (roundWinner == -1) {
        // Replay tied rounds. Bound unattended rooms when both clients vanish.
        if (++draws == 3) winner = -1;
    } else {
        draws = 0;
        if (++score[roundWinner] == 2) winner = roundWinner;
    }
    nextRound = tick + intermission;
}

Json::Value Match::view() const {
    Json::Value out;
    out["tick"] = tick;
    // One optional integer for both seats. Old readers ignore this extension.
    const int impact = int(fighters[0].impact) | (int(fighters[1].impact) << 4);
    if (impact) out["impact"] = impact;
    out["winnerSeat"] = winner;
    out["roundTick"] = roundTick;
    out["roundWinner"] = roundWinner;
    out["round"] = 1 + score[0] + score[1] - (roundWinner >= 0 ? 1 : 0);
    for (int points : score) out["score"].append(points);
    if (fighters[0].id == 1 || fighters[1].id == 1) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            for (int v : {f.route,f.orbY,f.orbVy,f.bounces,f.touched,f.returning,
                          f.mark,f.chill,f.storm,f.zone,f.iced}) row.append(v);
            out["ice"].append(std::move(row));
        }
    }
    if (fighters[0].cragReach || fighters[1].cragReach) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            for (int v : {f.route, f.destination, f.charged, f.reflect}) row.append(v);
            if (hammerKit == HammerKit::Aligned) row.append(f.cragReach);
            out["crag"].append(std::move(row));
        }
    }
    if (fighters[0].id == 7 || fighters[1].id == 7) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            if (f.id == 7) {
                for (int v : {f.phrase,f.phraseUntil,f.ward,f.echoX,f.echoLeft,f.fieldX,f.fieldLeft,
                              f.offense,f.charge,f.shotWait,f.land,f.stacks,f.markTicks}) row.append(v);
                for (const auto& w : f.waves)
                    for (int v : {w.x,w.dir,w.kind,w.left}) row.append(v);
            }
            out["music"].append(std::move(row));
        }
    }
    if (fighters[0].monkKit || fighters[1].monkKit) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            row.append(f.gust);
            if (f.monkKit) {
                for (int v : {f.route,f.zen,f.fadeZen,f.perfect,f.rest,f.karma,f.borrow,f.redirect,
                              f.focus,f.bead,f.beadDir,f.range,f.beadPower,f.cage,f.mirrorX,
                              f.mirrorDir,f.mirrorDamage,f.palmX,f.palm,f.palmPower}) row.append(v);
            }
            out["monk"].append(std::move(row));
        }
    }
    if (fighters[0].voltKit || fighters[1].voltKit) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            row.append(f.shock);
            if (f.voltKit) {
                for (int v : {f.route,f.cells,f.decay,f.amped,f.repeat,f.rodX,f.rod,f.detonate,
                              f.aim,f.bolt,f.force,f.parry,f.barrierX,f.barrier}) row.append(v);
                for (const auto& shot : f.shots)
                    for (int v : {shot.x,shot.dir,shot.kind,shot.damage}) row.append(v);
            }
            out["volt"].append(std::move(row));
        }
    }
    if (fighters[0].jadeKit || fighters[1].jadeKit) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            row.append(f.gust);
            if (f.jadeKit) {
                for (int v : {f.route, f.slip, f.echo, f.birdDir}) row.append(v);
                for (const auto& b : f.birds)
                    for (int v : {b.x,b.y,b.age,b.hit}) row.append(v);
                row.append(f.crossFrom);
                row.append(f.crossTick);
            }
            out["jade"].append(std::move(row));
        }
    }
    if (fighters[0].id == 8 || fighters[1].id == 8) {
        for (const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            if(f.id==8) for(int v : {f.route,f.wine,f.wineLeft,f.recut,f.originX,f.shadowTick,f.waveX,f.waveDir,f.waveLeft}) row.append(v);
            if (f.id==8 && (!f.blades.empty() || f.bladeHit>=0)) {
                row.append(f.bladeMask);
                row.append(f.bladeHit);
                for (const auto& b : f.blades)
                    for (int v : {b.slot,b.age,b.x,b.y,b.vx,b.vy}) row.append(v);
            }
            out["shen"].append(std::move(row));
        }
    }
    if (fighters[0].id==9 || fighters[1].id==9) {
        for(const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            row.append(f.tether);row.append(f.pullTo);
            if(f.id==9) for(int v : {f.route,f.bells,f.bellFade,f.ringPower,f.kicks}) row.append(v);
            out["ling"].append(std::move(row));
        }
    }
    if (fighters[0].id==10 || fighters[1].id==10) {
        for(const auto& f : fighters) {
            Json::Value row(Json::arrayValue);
            if(f.id==10) for(int v : {f.route,f.thread,f.dollX}) row.append(v);
            out["qian"].append(std::move(row));
        }
    }
    if (out.isMember("qian") || out.isMember("ling") || out.isMember("shen") || fighters[0].id <= 1 || fighters[1].id <= 1 || out.isMember("crag") || out.isMember("jade") || out.isMember("volt") || out.isMember("monk")) {
        auto& strikes = out["strikes"];
        strikes.append(strikeSeed);
        for (const auto& f : fighters) {
            strikes.append(f.chain);
            strikes.append(f.linkUntil);
            strikes.append(f.blow);
        }
    }
    for (int seat = 0; seat < 2; ++seat) {
        const auto& f = fighters[seat];
        Json::Value p;
        p["id"] = f.id;
        p["x"] = f.x;
        p["y"] = f.y;
        p["dir"] = f.dir;
        p["hp"] = f.hp;
        p["maxHp"] = fighterSpec(f).hp;
        p["rage"] = f.rage;
        p["canUlt"] = roundWinner == -2 && readyUltimate(f, fighters[1-seat]);
        p["altCool"] = f.altCool;
        // Keep the fightersV1 layout and the old directional HUD in sync.
        // Shen uses the existing secret timer slot for his independent counter.
        p["secretCool"] = f.id == 8 ? f.leanCool :
            (f.jadeKit || f.voltKit || f.monkKit || f.id == 7 ? f.altCool : f.cool);
        p["orbSlot"] = f.orbSlot;
        p["buff"] = f.buff;
        p["buffLeft"] = f.buffLeft;
        p["resist"] = f.resist;
        p["lock"] = f.lock;
        p["pose"] = f.pose;
        p["age"] = f.age;
        p["cool"] = f.cool;
        p["orb"] = f.orb;
        p["orbDir"] = f.orbDir;
        p["hit"] = f.hit;
        p["damage"] = f.damage;
        p["blocked"] = f.blocked;
        p["pressure"] = f.pressure;
        p["fatigue"] = f.fatigue;
        // Resume motion from this tick, including mid-jump and a connected dash.
        p["ack"] = f.ack;
        p["held"] = f.held;
        p["lastInput"] = f.lastInput;
        p["vy"] = f.vy;
        p["connected"] = f.connected;
        p["buffered"] = f.buffered;
        p["expires"] = f.expires;
        out["fighters"].append(p);
    }
    return out;
}
}

namespace arena {
Timeline::Timeline(int a, int b, std::uint32_t seed, HammerKit hammers, bool jade, bool volt, bool monk) : current(a,b,seed,hammers,jade,volt,monk) {
    history.push_back({current,{}});
}

bool Timeline::input(int seat, int keys, int seq, int at) {
    if (over() || current.roundWinner != -2 || seat < 0 || seat > 1) return false;
    if (at >= 0) {
        if (seq <= 0 || (seq <= lastSeq[seat] && !(lastSeq[seat] > 2147483600 && seq < 64)))
            return false;

    } else {
        at = ticks(); // old clients have no clock estimate
    }
    // A client never advances the clock, rewrites an earlier input of its own,
    // moves before the countdown or changes an already committed round result.
    const int first = history.front().before.ticks();
    at = std::clamp(at, std::max(first, lastAt[seat]), ticks());
    const int slot = at - first;
    auto& edges = history[slot].inputs;
    if (edges.size() >= 32) return false;
    if (seq > 0) lastSeq[seat] = seq;
    lastAt[seat] = at;
    edges.push_back({seat, keys, seq});
    if (at == ticks()) {
        current.input(seat, keys, seq);
        return true;
    }
    // Restore the pre-input state and replay each subsequent step in order.
    // No notifications, room revisions or persistence occur during replay.
    const int end = ticks();
    current = history[slot].before;
    for (int i = slot; i <= end-first; ++i) {
        history[i].before = current;
        for (const auto& e : history[i].inputs) current.input(e.seat,e.keys,e.seq);
        if (i < end-first) current.step();
        if (current.over()) {
            // A retroactive KO must not move the published network clock back.
            current.tick = end + 1;
            break;
        }
    }
    return true;
}

void Timeline::step() {
    if (over()) return;
    current.step();
    if (current.roundTick <= countdown || current.roundWinner != -2) {
        history.clear();
        if (current.roundTick == 0) lastSeq.fill(0);
    }
    history.push_back({current,{}});
    if (history.size() > window+1) history.pop_front();
}

Json::Value Timeline::view(bool rollback) const {
    auto state = current.view();
    if (!rollback || current.roundWinner != -2) return state;
    // Supplement the legacy snapshot with the remaining deterministic state.
    auto& replay = state["replay"];
    replay["draws"] = current.draws;
    for (const auto& f : current.fighters) {
        if (!current.fighters[0].id || !current.fighters[1].id)
            replay["blaze"].append(f.reversal);
        replay["extra"].append(f.orbDamage);
        replay["extra"].append(f.pressureUntil);
        replay["extra"].append(f.pressed);
    }
    // Include recent input edges for re-simulation across skipped snapshots.
    for (const auto& frame : history) {
        for (const auto& e : frame.inputs) {
            Json::Value row(Json::arrayValue);
            row.append(frame.before.ticks());
            row.append(e.seat);
            row.append(e.keys);
            row.append(e.seq);
            replay["edges"].append(std::move(row));
        }
    }
    return state;
}
}
