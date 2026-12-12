#include "Arena.h"
#include <algorithm>
#include <cstdlib>

namespace arena {
namespace {
void pose(Fighter& f, int value) {
    if (f.pose != value) {
        f.pose = value;
        f.age = 0;
        f.connected = false;
    }
}
int clampX(int x) { return std::clamp(x, 48, 952); }
int duration(const Fighter& f) {
    switch (f.pose) {
        case Punch: return 16;
        case Kick: return 21;
        case Special: return 34;
        case Hurt: return 11;
        case Rising: return 26;
        case Sweep: return 23;
        default: return 0;
    }
}
int contact(Fighter& f, const Fighter& other) {
    const int dx = (other.x - f.x) * f.dir;
    const int dy = other.y - f.y;
    if (f.orb >= 0 && std::abs(f.orb - other.x) < 42 && other.y < 80) {
        f.orb = -1;
        return 18;
    }
    if (f.connected || dx < 0) return 0;
    int damage = 0;
    if (f.pose == Punch && f.age >= 3 && f.age <= 7 && dx <= 108 && std::abs(dy) < 80)
        damage = 10;
    if (f.pose == Kick && f.age >= 2 && f.age <= 16 && dx <= 125 && dy >= -145 && dy <= 70)
        damage = 14;
    if (f.pose == Special && f.id == 0 && f.age >= 6 && f.age <= 18 && dx <= 124 && other.y < 91)
        damage = 22;
    if (f.pose == Rising && f.age >= 4 && f.age <= 13 && dx <= 105 && dy <= 150)
        damage = 16;
    if (f.pose == Sweep && f.age >= 5 && f.age <= 12 && dx <= 139 && other.y < 28)
        damage = 13;
    if (damage) f.connected = true;
    return damage;
}
}

Match::Match(int first, int second) {
    resetRound(first, second);
}

void Match::resetRound(int first, int second) {
    fighters = {};
    fighters[0].id = first;
    fighters[0].x = 265;
    fighters[1].id = second;
    fighters[1].x = 735;
    fighters[1].dir = -1;
    roundTick = nextRound = 0;
    roundWinner = -2;
}

void Match::input(int seat, int keys) {
    if (over() || roundWinner != -2) return;
    auto& f = fighters[seat];
    const int tapped = keys & ~f.held;
    // Keep the direction at press time even if the stick returns to centre first.
    f.pressed |= tapped;
    if (tapped & (Jump | Strike | Skill)) {
        f.buffered = keys & (Jump | Strike | Skill | Up | Low);
        f.expires = tick + 7;
    }
    f.held = keys;
    f.lastInput = tick;
}

void Match::move(Fighter& f, int facing) {
    ++f.age;
    if (f.cool) --f.cool;
    if (tick - f.lastInput > 24) f.held = 0;
    int keys = f.held | f.pressed;
    f.pressed = 0;
    if (f.orb >= 0) {
        f.orb += 11 * f.orbDir;
        if (f.orb < 0 || f.orb > 1000) f.orb = -1;
    }
    if (duration(f) && f.age >= duration(f)) pose(f, Idle);
    if (!duration(f)) {
        if (f.buffered && tick <= f.expires)
            keys = (keys & ~(Up | Low)) | f.buffered;
        f.buffered = 0;
        f.dir = facing;
        if (!f.y && (keys & Guard)) pose(f, Block);
        else {
            if (!f.y && (keys & Jump)) f.vy = 16;
            const bool air = f.y || f.vy;
            const int dx = ((keys & Right) != 0) - ((keys & Left) != 0);
            f.x += dx * 5;
            if (!air && (keys & Skill) && !f.cool) {
                pose(f, Special);
                f.cool = 3 * rate;
            } else if (keys & Strike) {
                pose(f, air ? Kick : (keys & Up) ? Rising : (keys & Low) ? Sweep : Punch);
            } else pose(f, air ? Air : dx ? Walk : Idle);
        }
    } else if (f.pose == Kick) {
        f.x += 4 * f.dir;
    } else if (f.pose == Special) {
        if (f.id == 0 && f.age >= 4 && f.age <= 17 && !f.connected)
            f.x += 15 * f.dir;
        if (f.id == 1 && f.age == 9) {
            f.orbDir = f.dir;
            f.orb = f.x + 50 * f.dir;
        }
    }
    f.x = clampX(f.x);
    if (f.vy || f.y) {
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
    const int facing = a.x <= b.x ? 1 : -1;
    move(a, facing);
    move(b, -facing);
    if (a.y < 85 && b.y < 85 && std::abs(a.x-b.x) < 64) {
        const int mid = std::clamp((a.x+b.x)/2, 80, 920);
        a.x = mid - facing*32;
        b.x = mid + facing*32;
    }
    // Resolve both contacts before applying either hit, allowing a double KO.
    const int hits[] = {contact(b,a), contact(a,b)};
    const bool launch[] = {b.pose == Rising, a.pose == Rising};
    for (int i = 0; i < 2; ++i) {
        auto& f = fighters[i];
        if (!hits[i]) continue;
        f.hit = tick;
        f.damage = f.pose == Block ? 0 : hits[i];
        f.x = clampX(f.x + (i ? facing : -facing) * (f.damage ? 24 : 8));
        if (f.damage) {
            f.hp = std::max(0, f.hp - f.damage);
            if (launch[i]) f.vy = 10;
            pose(f, f.hp ? Hurt : Down);
            f.age = 0;
        }
    }
    if (a.hp && b.hp && roundTick < endTick) return;
    roundWinner = a.hp == b.hp ? -1 : a.hp > b.hp ? 0 : 1;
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
    out["winnerSeat"] = winner;
    out["roundTick"] = roundTick;
    out["roundWinner"] = roundWinner;
    out["round"] = 1 + score[0] + score[1] - (roundWinner >= 0 ? 1 : 0);
    for (int points : score) out["score"].append(points);
    for (const auto& f : fighters) {
        Json::Value p;
        p["id"] = f.id;
        p["x"] = f.x;
        p["y"] = f.y;
        p["dir"] = f.dir;
        p["hp"] = f.hp;
        p["pose"] = f.pose;
        p["age"] = f.age;
        p["cool"] = f.cool;
        p["orb"] = f.orb;
        p["orbDir"] = f.orbDir;
        p["hit"] = f.hit;
        p["damage"] = f.damage;
        out["fighters"].append(p);
    }
    return out;
}
}
