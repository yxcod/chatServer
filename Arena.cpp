#include "Arena.h"
#include <algorithm>
#include <cstdlib>
#include <random>

namespace arena {
namespace {
// Keep the order and integer tick values in sync with the offline simulation.
enum Kind { Dash=1, Bolt, Wave, Armor, Haste, Fury, Regen };
constexpr int reversalTicks = 16, wheelBuffer = 1024, wheelSpeed = 13;
constexpr int trapTicks = 90, eclipseHit = 38, eclipseDuration = 54;
bool bound(int p) { return p == Trapped || p == Sealed; }
bool controlled(int p) { return bound(p) || p == Lifted || p == Launched || p == Stunned || p == Reeling || p == Knocked; }
constexpr int comboDamage[] = {0,9,10,12,20};
constexpr int linkWindow = rate / 2;
// Copy the PRNG state with the match. Rollback must replay the original
// branch even when a late block changes where a sequence starts.
int opener(std::uint32_t& x) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x < 3006477107u ? 1 : -1; // 70% of the 32-bit range.
}
// Power: speed for dash/bolt, radius for wave, ticks for buffs.
// Control: positive = stun ticks, negative = launch velocity.
struct Move { int kind, damage, power, control, cooldown = 0; };
struct Hero { int hp, speed, punch, tempo; Move moves[4]; };
constexpr Hero heroes[] = {
    {265, 5, 11, 16, {{Dash,22,15,0,180}, {Wave,18,170,30,270}, {Bolt,18,12,0}, {Dash,53,26,-13,0}}}, // blaze
    {280, 5, 9, 16, {{Bolt,18,11,0,180}, {Wave,16,182,-10,240}, {Dash,16,12,38}, {Bolt,32,17,96,0}}}, // frost
    {295, 4, 12, 24, {{Wave,18,160,-12,300}, {Dash,16,11,34,360}, {Wave,15,242,0}, {Armor,0,360,0,0}}}, // crag
    {260, 7, 10, 12, {{Dash,22,19,0,132}, {Bolt,18,16,0,195}, {Wave,23,165,-11}, {Haste,0,420,0,0}}}, // jade
    {250, 6, 12, 17, {{Dash,21,17,24,186}, {Bolt,19,18,0,252}, {Wave,23,195,-12}, {Fury,0,390,0,0}}}, // volt
    {275, 4, 10, 17, {{Bolt,17,9,-10,195}, {Dash,20,14,0,216}, {Wave,19,192,42}, {Regen,0,360,0,0}}}, // tide
    {270, 6, 9, 15, {{Wave,17,215,28,204}, {Bolt,16,13,0,198}, {Dash,18,17,-10}, {Wave,37,354,78,0}}}, // petal
};
static_assert(sizeof(heroes)/sizeof(Hero) == fighterCount, "Missing fighter");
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
        case Reeling: case Knocked: return f.lock;
        case Launched: case Stunned: return f.lock;
        case Rising: return 26;
        case Sweep: return 23;
        default: return 0;
    }
}
bool canUlt(const Fighter& f, bool trapped = false) {
    return !f.fatigue && f.rage == 100 && !f.y && (!duration(f) || (f.pose == Punch && f.connected)
        || (f.pose == Wheel && trapped))
        && (heroes[f.id].moves[3].kind != Bolt || f.orb < 0);
}
int boost(const Fighter& f, int damage) {
    return f.buff == Fury ? damage * 3 / 2 : damage;
}
struct Hit { int damage = 0, control = 0; bool normal = false; int effect = Idle, height = 0, blow = 0; };
Hit contact(Fighter& f, const Fighter& other) {
    const int dx = (other.x - f.x) * f.dir;
    const int dy = other.y - f.y;
    const auto& hero = heroes[f.id];
    if (f.pose == Eclipse && f.age == eclipseHit && other.pose == Sealed)
        return {80, 0, false, Eclipse};
    // A projectile can land while the caster is punching. Preserve its source.
    if (f.orb >= 0 && std::abs(f.orb - other.x) < 42 && other.y < 80) {
        f.orb = -1;
        if (f.id == 0 && f.orbSlot == 1) return {10, trapTicks, false, Wheel};
        return {f.orbDamage, hero.moves[f.orbSlot].control};
    }
    if (f.connected) return {};
    if (f.pose == Dragon && f.age >= 4 && f.age <= 11 && dx >= 0 && dx <= 122 && dy >= -68 && dy <= 140) {
        f.connected = true;
        return {26, -f.vy, false, Dragon, f.y};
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
        control = skill.control;
    } else if (dx >= 0) {
        const int start = std::abs(f.chain)==4 ? 6 : 3;
        if (f.pose == Punch && f.age >= start && f.age <= start+4 && dx <= 108 && std::abs(dy) < 80) {
            if (f.chain && other.pose != Block) {
                f.connected = true;
                const int lock = f.chain == 4 ? 24 : f.chain == -4 ? 32 : 0;
                return {comboDamage[std::abs(f.chain)], lock, true, Punch, 0, f.chain};
            }
            damage = hero.punch;
        }
        if (f.pose == Kick && f.age >= 2 && f.age <= 16 && dx <= 125 && dy >= -145 && dy <= 70)
            damage = 14;
        if (f.pose == Rising && f.age >= 4 && f.age <= 13 && dx <= 105 && dy <= 150) {
            damage = 16;
            control = -11;
        }
        if (f.pose == Sweep && f.age >= 5 && f.age <= 12 && dx <= 139 && other.y < 28)
            damage = 13;
    }
    if (damage) f.connected = true;
    return {boost(f, damage), control, f.pose == Punch};
}
void takeHit(Fighter& f, Hit hit, int away, int tick) {
    if (!hit.damage || !f.hp) return;
    f.hit = tick;
    f.blow = hit.blow;
    f.blocked = f.pose == Block;
    const int damage = f.buff == Armor ? (hit.damage + 1) / 2 : hit.damage;
    f.damage = f.blocked ? std::max(1, (damage * 15 + 50) / 100) : damage;
    if (f.buff != Armor && !bound(f.pose) && (f.blocked || (hit.effect != Wheel && hit.effect != Dragon)))
        f.x = clampX(f.x + away * (f.blocked ? 4 : hit.blow ? 10 : 20));
    f.hp = std::max(0, f.hp - f.damage);
    if (!f.hp) { pose(f, Down); return; }
    if (f.blocked) return;
    f.chain = f.linkUntil = 0;
    f.pressure = 0;
    // Follow-up hits still hurt, but cannot reset a stun or chain hard control.
    if (f.buff == Armor || f.pose == Finisher || f.pose == Eclipse || controlled(f.pose)) return;
    if (hit.control && !f.resist) {
        f.rage = std::max(0, f.rage - 15);
        if (hit.effect == Punch) {
            f.dir = -away;
            f.lock = hit.control;
            if (hit.blow < 0) f.y = f.vy = 0;
            pose(f, hit.blow > 0 ? Reeling : Knocked);
        } else if (hit.effect == Wheel) {
            f.y = f.vy = 0;
            f.lock = trapTicks;
            pose(f, Trapped);
        } else if (hit.effect == Dragon) {
            // Travel with the fist, then fall under the same gravity without horizontal knockback.
            f.dir = -away;
            f.y = hit.height + 28;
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
    if (target.hit != tick) return;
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
void burn(Fighter& f, int tick) {
    if (f.pose != Trapped || !f.age || f.age % 15) return;
    f.hp = std::max(0, f.hp - 3);
    f.hit = tick;
    f.damage = 3;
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

Match::Match(int first, int second, std::uint32_t seed)
    : strikeSeed(seed ? seed : (std::random_device{}() | 1u)) {
    resetRound(first, second);
}

void Match::resetRound(int first, int second) {
    fighters = {};
    fighters[0].id = std::clamp(first, 0, fighterCount-1);
    fighters[0].x = 265;
    fighters[1].id = std::clamp(second, 0, fighterCount-1);
    fighters[1].x = 735;
    fighters[1].dir = -1;
    for (auto& f : fighters) f.hp = heroes[f.id].hp;
    roundTick = nextRound = 0;
    roundWinner = -2;
}

void Match::input(int seat, int keys, int sequence) {
    if (over() || roundWinner != -2) return;
    auto& f = fighters[seat];
    int tapped = keys & ~f.held;
    if (!canUlt(f, fighters[1-seat].pose == Trapped)) tapped &= ~Ultimate;
    const int facing = f.x <= fighters[1-seat].x ? 1 : -1;
    const int back = facing > 0 ? Left : Right, forward = facing > 0 ? Right : Left;
    if (!f.id && roundTick >= countdown && ((keys & 3) == back || (f.held & 3) == back))
        f.reversal = facing * (tick + reversalTicks);
    f.pressed |= tapped;
    constexpr int attacks = Jump | Strike | Skill | Alt;
    if (tapped & attacks) {
        f.buffered = keys & (attacks | Up | Low);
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
    const auto& hero = heroes[f.id];
    ++f.age;
    if (f.blow && tick-f.hit > 32) f.blow = 0;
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
    if (tick - f.lastInput > 24) f.held = 0;
    int keys = (f.held & ~Ultimate) | f.pressed;
    f.pressed = 0;
    if (f.orb >= 0) {
        const int speed = !f.id && f.orbSlot == 1 ? wheelSpeed : hero.moves[f.orbSlot].power;
        f.orb += speed * f.orbDir;
        if (f.orb < 0 || f.orb > 1000) f.orb = -1;
    }
    if (duration(f) && f.age >= duration(f)) pose(f, Idle);
    // An incoming hit can change the pose, but never shorten exhaustion.
    if (f.fatigue) {
        f.buffered = 0;
        if (!duration(f)) pose(f, Tired);
    } else if ((keys & Ultimate) && canUlt(f)) {
        f.dir = facing;
        f.buffered = f.rage = 0;
        pose(f, Finisher);
        const auto& ult = hero.moves[3];
        if (ult.kind >= Armor) {
            f.buff = ult.kind;
            f.buffLeft = ult.power;
        }
    } else if (!duration(f)) {
        if (f.buffered && tick <= f.expires)
            keys = (keys & ~(Up | Low)) | f.buffered;
        f.buffered = 0;
        f.dir = facing;
        const int back = facing > 0 ? Left : Right;
        // Old clients send bit 4. Treat it as a retreat, too.
        if (!f.y && (keys == back || keys == LegacyGuard)) {
            pose(f, Block);
            f.x -= facing * std::max(1, hero.speed / 3);
        } else {
            if (!f.y && (keys & Jump)) f.vy = 16;
            const bool air = f.y || f.vy;
            const int dx = ((keys & Right) != 0) - ((keys & Left) != 0);
            f.x += dx * (hero.speed + (f.buff == Haste ? 3 : 0));
            const int action = (keys & Skill) ? ((keys & Low) ? 2 : 0) : (keys & Alt) ? 1 : -1;
            // Direction selects the move. Its button owns the timer and duration.
            const int button = action == 1 ? 1 : 0;
            int& cool = button == 1 ? f.altCool : f.cool;
            const bool wheel = !f.id && action == 1 && (keys & wheelBuffer);
            if (!air && action >= 0 && !cool && (f.orb < 0 || (!wheel && hero.moves[action].kind != Bolt))) {
                if (wheel) pose(f, Wheel);
                else if (!f.id && action == 0 && (keys & Up)) pose(f, Dragon);
                else pose(f, action == 2 ? Secret : action == 1 ? Burst : Special);
                cool = hero.moves[button].cooldown;
            } else if (keys & Strike) {
                pose(f, air ? Kick : (keys & Up) ? Rising : (keys & Low) ? Sweep : Punch);
                if (!f.id && f.pose == Punch) {
                    if (tick <= f.linkUntil) f.chain += f.chain > 0 ? 1 : -1;
                    else f.chain = opener(strikeSeed);
                    f.linkUntil = 0;
                }
            } else pose(f, air ? Air : dx ? Walk : Idle);
        }
    } else if (f.pose == Punch && std::abs(f.chain)>1 && f.age<=3) {
        f.x += 4 * f.dir;
    } else if (f.pose == Reeling && f.age>=6 && f.age<16) {
        f.x -= (16-f.age)*f.dir;
    } else if (f.pose == Dragon) {
        if (f.age == 4) f.vy = 15;
        if (f.age <= 7 && !f.connected) f.x += 5 * f.dir;
    } else if (f.pose == Wheel && f.age == 9) {
        f.orbSlot = 1;
        f.orbDir = f.dir;
        f.orb = f.x + 50 * f.dir;
        f.orbDamage = 10;
    } else if (f.pose == Kick) {
        f.x += 4 * f.dir;
    } else if (f.pose == Launched && f.age < 12) {
        f.x -= 5 * f.dir;
    } else if (slot(f.pose) >= 0) {
        const auto& skill = hero.moves[slot(f.pose)];
        if (skill.kind == Dash && f.age >= 4 && f.age <= 17 && !f.connected)
            f.x += skill.power * f.dir;
        if (skill.kind == Bolt && f.age == 9) {
            f.orbSlot = slot(f.pose);
            f.orbDir = f.dir;
            f.orb = f.x + 50 * f.dir;
            f.orbDamage = boost(f, skill.damage);
        }
    }
    if (f.chain && f.pose != Punch && (f.pose > Walk || tick > f.linkUntil))
        f.chain = f.linkUntil = 0;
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
    // Convert the trap before either seat advances, including its final tick.
    ignite(a,b,facing);
    ignite(b,a,-facing);
    move(a, facing);
    move(b, -facing);
    if (a.y < 85 && b.y < 85 && std::abs(a.x-b.x) < 64) {
        const int mid = std::clamp((a.x+b.x)/2, 80, 920);
        if (bound(a.pose)) b.x = clampX(a.x + facing*64);
        else if (bound(b.pose)) a.x = clampX(b.x - facing*64);
        else { a.x = mid - facing*32; b.x = mid + facing*32; }
    }
    // Resolve both contacts before applying either hit, allowing a double KO.
    const Hit hits[] = {contact(b,a), contact(a,b)};
    // Award both gains before either loss to keep simultaneous hits symmetric.
    for (int i=0; i<2; ++i) {
        auto& attacker = fighters[1-i];
        if (hits[i].damage && hits[i].normal) {
            // A guarded punch advances the string without granting rage or hit effects.
            if (fighters[i].pose != Block) attacker.rage = std::min(100, attacker.rage + 20);
            if (attacker.chain && std::abs(attacker.chain) < 4) attacker.linkUntil = tick + linkWindow;
        }
    }
    burn(a,tick);
    burn(b,tick);
    takeHit(a, hits[0], -facing, tick);
    takeHit(b, hits[1], facing, tick);
    if (a.hp && b.hp && roundTick < endTick) {
        pressureOnBlock(a, b, tick);
        pressureOnBlock(b, a, tick);
        return;
    }
    const int balance = a.hp * heroes[b.id].hp - b.hp * heroes[a.id].hp;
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
    out["winnerSeat"] = winner;
    out["roundTick"] = roundTick;
    out["roundWinner"] = roundWinner;
    out["round"] = 1 + score[0] + score[1] - (roundWinner >= 0 ? 1 : 0);
    for (int points : score) out["score"].append(points);
    if (!fighters[0].id || !fighters[1].id) {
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
        p["maxHp"] = heroes[f.id].hp;
        p["rage"] = f.rage;
        p["canUlt"] = roundWinner == -2 && canUlt(f, fighters[1-seat].pose == Trapped);
        p["altCool"] = f.altCool;
        // Keep the fightersV1 layout and the old directional HUD in sync.
        p["secretCool"] = f.cool;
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
Timeline::Timeline(int a, int b, std::uint32_t seed) : current(a,b,seed) {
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
