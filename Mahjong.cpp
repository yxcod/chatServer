#include "Mahjong.h"
#include <algorithm>
#include <random>

namespace mahjong {
namespace {
using Counts = std::array<int,34>;
bool groups(Counts& c) {
    int i = 0;
    while (i < 34 && !c[i]) ++i;
    if (i == 34) return true;
    if (c[i] >= 3) {
        c[i] -= 3;
        bool ok = groups(c);
        c[i] += 3;
        if (ok) return true;
    }
    if (i >= 27 || i%9 > 6 || !c[i+1] || !c[i+2]) return false;
    --c[i]; --c[i+1]; --c[i+2];
    bool ok = groups(c);
    ++c[i]; ++c[i+1]; ++c[i+2];
    return ok;
}
bool seven(const Counts& c) {
    return std::count(c.begin(), c.end(), 2) == 7;
}
int count(const Tiles& hand, int tile) {
    return static_cast<int>(std::count(hand.begin(), hand.end(), tile));
}
void take(Tiles& hand, int tile, int n = 1) {
    while (n-- > 0) hand.erase(std::find(hand.begin(), hand.end(), tile));
}
Json::Value action(const std::string& kind, int tile) {
    Json::Value a;
    a["kind"] = kind;
    a["tile"] = tile;
    return a;
}
Json::Value tiles(const Tiles& values) {
    Json::Value out(Json::arrayValue);
    for (int v : values) out.append(v);
    return out;
}
}

bool wins(const Tiles& hand) {
    if (hand.size() > 14 || hand.size()%3 != 2) return false;
    Counts c{};
    for (int t : hand) if (t < 0 || t >= 34 || ++c[t] > 4) return false;
    if (seven(c)) return true;
    for (int i=0; i<34; ++i) {
        if (c[i]<2) continue;
        c[i]-=2;
        if (groups(c)) return true;
        c[i]+=2;
    }
    return false;
}

void Table::start() {
    *this = Table{};
    for (int i=0; i<136; ++i) wall.push_back(i%34);
    std::random_device rng;
    std::shuffle(wall.begin(), wall.end(), rng);
    for (int i=0; i<4; ++i) {
        melds[i] = Json::arrayValue;
        for (int j=0; j<13; ++j) {
            hands[i].push_back(wall.back());
            wall.pop_back();
        }
    }
    draw(0);
}

void Table::record(int seat, const std::string& kind, int tile) {
    last = action(kind, tile);
    last["seat"] = seat;
    ++step;
}

void Table::draw(int seat, bool afterKong) {
    source = -1;
    turn = seat;
    supplement = afterKong;
    hasDrawn = true;
    choices = Json::arrayValue;
    if (wall.empty()) { winner = -2; return; }
    auto& h = hands[turn];
    h.push_back(wall.back());
    wall.pop_back();
    if (wins(h)) choices.append(action("hu", h.back()));
    if (wall.empty()) return;
    for (int t=0; t<34; ++t)
        if (count(h,t)==4) choices.append(action("hidden",t));
    for (const auto& m : melds[turn])
        if (m["kind"]=="peng" && count(h,m["tile"].asInt()))
            choices.append(action("add",m["tile"].asInt()));
}

// One decision at a time. A pass waives all claims on this discard.
// Win before pong/kong before chow, nearest seat first within a tier.
void Table::respond() {
    choices = Json::arrayValue;
    int best = 0;
    for (int d=1; d<=3; ++d) {
        int seat = (source+d)%4;
        if (passed[seat]) continue;
        Tiles h = hands[seat];
        Json::Value list(Json::arrayValue);
        int priority = 0;
        if (!upgrading) {
            if (d==1 && offered<27) {
                for (int a=offered-2; a<=offered; ++a) {
                    if (a<0 || a%9>6 || a+2>=27) continue;
                    bool ok = true;
                    for (int t=a; t<=a+2; ++t)
                        if (t!=offered && !count(h,t)) ok=false;
                    if (ok) { list.append(action("chi",a)); priority=1; }
                }
            }
            if (count(h,offered)>=2) {
                list.append(action("peng",offered));
                if (!wall.empty() && count(h,offered)==3)
                    list.append(action("gang",offered));
                priority=2;
            }
        }
        h.push_back(offered);
        if (wins(h)) { list.append(action("hu",offered)); priority=3; }
        if (priority>best) {
            best=priority;
            choices=list;
            turn=seat;
        }
    }
    if (best) { choices.append(action("pass",offered)); return; }
    if (upgrading) {
        for (auto& m : melds[source])
            if (m["tile"]==offered && m["kind"]=="peng") m["kind"]="gang";
        upgrading=false;
        draw(source,true);
    } else draw((source+1)%4);
}

void Table::settle(int seat) {
    winner=seat;
    const bool self = source<0;
    auto& h=hands[seat];
    if (!self) {
        h.push_back(offered);
        if (!upgrading) rivers[source].pop_back();
    }
    Counts c{};
    for (int t:h) ++c[t];
    bool pure=h.front()<27, triples=true;
    for (int t:h) if (t/9!=h.front()/9) pure=false;
    for (int n:c) if (n==1 || n==4) triples=false;
    for (const auto& m:melds[seat]) {
        if (m["kind"]=="chi") triples=false;
        if (m["tile"].asInt()/9!=h.front()/9) pure=false;
    }
    auto& tags=result["tags"];
    tags.append(self ? "self" : upgrading ? "rob" : "win");
    int unit=1;
    if (seven(c)) { tags.append("seven"); unit+=2; }
    else if (triples) { tags.append("triples"); unit+=2; }
    if (pure) { tags.append("pure"); unit+=3; }
    if (self && supplement) { tags.append("bloom"); ++unit; }
    result["from"]=source;
    result["unit"]=unit;
    for (int i=0; i<4; ++i)
        result["scores"].append(i==seat ? (self?3:1)*unit : (self||i==source ? -unit : 0));
    record(seat,"hu",h.back());
    choices=Json::arrayValue;
}

bool Table::play(int seat, const Json::Value& a) {
    if (finished() || seat!=turn || !a.isObject() || !a["kind"].isString() ||
        !a["tile"].isInt()) return false;
    const int tile=a["tile"].asInt();
    if (tile<0 || tile>=34) return false;
    const auto kind=a["kind"].asString();
    auto& h=hands[seat];
    if (kind=="discard") {
        if (responding() || !count(h,tile)) return false;
        take(h,tile);
        rivers[seat].push_back(tile);
    } else {
        bool allowed=false;
        for (const auto& option:choices)
            if (option["kind"]==kind && option["tile"]==tile) allowed=true;
        if (!allowed) return false;
        if (kind=="hu") { settle(seat); return true; }
        if (kind=="pass") { passed[seat]=true; ++step; respond(); return true; }
        if (kind=="add") {
            take(h,tile);
            upgrading=true;
        } else {
            Json::Value m=action(kind,tile);
            m["from"]=source;
            if (kind=="hidden") take(h,tile,4);
            else {
                rivers[source].pop_back();
                if (kind=="chi") {
                    for (int t=tile;t<=tile+2;++t) if (t!=offered) take(h,t);
                } else take(h,tile,kind=="peng"?2:3);
            }
            melds[seat].append(m);
            record(seat,kind,tile);
            if (kind=="gang" || kind=="hidden") draw(seat,true);
            else {
                source=-1;
                hasDrawn=false;
                choices=Json::arrayValue;
            }
            return true;
        }
    }
    source=seat;
    offered=tile;
    passed.fill(false);
    record(seat,kind,tile);
    respond();
    return true;
}

void Table::timeout() {
    if (finished()) return;
    if (responding()) play(turn,action("pass",offered));
    else play(turn,action("discard",hands[turn].back()));
}

// Construct an allow-listed view. Never serialize the wall or other hands.
Json::Value Table::view(int seat) const {
    Json::Value out;
    out["turn"]=turn;
    out["step"]=step;
    out["source"]=source;
    out["remaining"]=static_cast<int>(wall.size());
    out["winner"]=winner;
    out["last"]=last;
    out["result"]=result;
    if (last["kind"]=="hidden" && last["seat"]!=seat) out["last"]["tile"]=-1;
    out["hand"]=tiles(hands.at(seat));
    out["drawn"]=!finished() && seat==turn && !responding() && hasDrawn;
    out["options"]=seat==turn ? choices : Json::Value(Json::arrayValue);
    for (int i=0; i<4; ++i) {
        out["counts"].append(static_cast<int>(hands[i].size()));
        out["rivers"].append(tiles(rivers[i]));
        auto open=melds[i];
        if (i!=seat && !finished())
            for (auto& m:open) if (m["kind"]=="hidden") m["tile"]=-1;
        out["melds"].append(open);
        if (finished()) out["reveal"].append(tiles(hands[i]));
    }
    return out;
}
}
