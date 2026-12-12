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
int clampX(int x) { return std::clamp(x, 55, 945); }
int duration(const Fighter& f) {
    switch (f.pose) {
        case Punch: return 13;
        case Kick: return 15;
        case Special: return 23;
        case Hurt: return 8;
        default: return 0;
    }
}
int contact(Fighter& f, const Fighter& other) {
    const int dx = (other.x - f.x) * f.dir;
    const int dy = other.y - f.y;
    if (f.orb >= 0 && std::abs(f.orb - other.x) < 50 && other.y < 96) {
        f.orb = -1;
        return 18;
    }
    if (f.connected || dx < 0) return 0;
    int damage = 0;
    if (f.pose == Punch && f.age >= 3 && f.age <= 6 && dx <= 135 && std::abs(dy) < 95)
        damage = 10;
    if (f.pose == Kick && f.age >= 2 && f.age <= 11 && dx <= 155 && dy >= -155 && dy <= 80)
        damage = 14;
    if (f.pose == Special && f.id == 0 && f.age >= 4 && f.age <= 11 && dx <= 150 && other.y < 110)
        damage = 22;
    if (damage) f.connected = true;
    return damage;
}
}

Match::Match(int first, int second) {
    fighters[0].id = first;
    fighters[0].x = 265;
    fighters[1].id = second;
    fighters[1].x = 735;
    fighters[1].dir = -1;
}

void Match::input(int seat, int keys) {
    auto& f = fighters[seat];
    // Latch taps shorter than a simulation step, including simultaneous jump + strike.
    f.pressed |= keys & ~f.held;
    f.held = keys;
    f.lastInput = tick;
}

void Match::move(Fighter& f, int facing) {
    ++f.age;
    if (f.cool) --f.cool;
    if (tick - f.lastInput > 12) f.held = 0;
    const int keys = f.held | f.pressed;
    f.pressed = 0;
    if (f.orb >= 0) {
        f.orb += 21 * f.orbDir;
        if (f.orb < 0 || f.orb > 1000) f.orb = -1;
    }
    if (duration(f) && f.age >= duration(f)) pose(f, Idle);
    if (!duration(f)) {
        f.dir = facing;
        if (!f.y && (keys & Guard)) pose(f, Block);
        else {
            if (!f.y && (keys & Jump)) f.vy = 22;
            const bool air = f.y || f.vy;
            const int dx = ((keys & Right) != 0) - ((keys & Left) != 0);
            f.x += dx * 9;
            if (!air && (keys & Skill) && !f.cool) {
                pose(f, Special);
                f.cool = 90;
            } else if (keys & Strike) pose(f, air ? Kick : Punch);
            else pose(f, air ? Air : dx ? Walk : Idle);
        }
    } else if (f.pose == Kick) {
        f.x += 6 * f.dir;
    } else if (f.pose == Special) {
        if (f.id == 0 && f.age >= 3 && f.age <= 10 && !f.connected)
            f.x += 26 * f.dir;
        if (f.id == 1 && f.age == 7) {
            f.orbDir = f.dir;
            f.orb = f.x + 60 * f.dir;
        }
    }
    f.x = clampX(f.x);
    if (f.vy || f.y) {
        f.y = std::max(0, f.y + f.vy);
        f.vy = f.y ? f.vy - 2 : 0;
    }
}

void Match::step() {
    if (over()) return;
    if (++tick <= countdown) {
        for (auto& f : fighters) f.pressed = 0;
        return;
    }
    auto& a = fighters[0];
    auto& b = fighters[1];
    const int facing = a.x <= b.x ? 1 : -1;
    move(a, facing);
    move(b, -facing);
    if (a.y < 100 && b.y < 100 && std::abs(a.x-b.x) < 76) {
        const int mid = std::clamp((a.x+b.x)/2, 93, 907);
        a.x = mid - facing*38;
        b.x = mid + facing*38;
    }
    // Resolve both contacts before applying either hit, allowing a double KO.
    const int hits[] = {contact(b,a), contact(a,b)};
    for (int i = 0; i < 2; ++i) {
        auto& f = fighters[i];
        if (!hits[i]) continue;
        f.hit = tick;
        f.damage = f.pose == Block ? 0 : hits[i];
        f.hp = std::max(0, f.hp - f.damage);
        f.x = clampX(f.x + (i ? facing : -facing) * (f.damage ? 30 : 9));
        if (f.damage) {
            pose(f, f.hp ? Hurt : Down);
            f.age = 0;
        }
    }
    if (!a.hp || !b.hp || tick >= endTick)
        winner = a.hp == b.hp ? -1 : a.hp > b.hp ? 0 : 1;
}

Json::Value Match::view() const {
    Json::Value out;
    out["tick"] = tick;
    out["winnerSeat"] = winner;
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
