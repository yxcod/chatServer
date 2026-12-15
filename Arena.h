#pragma once
#include <array>
#include <cstdint>
#include <json/json.h>

namespace arena {
enum Key { Left=1, Right=2, LegacyGuard=4, Jump=8, Strike=16, Skill=32, Up=64, Low=128, Alt=256, Ultimate=512 };
enum Pose { Idle, Walk, Block, Air, Punch, Kick, Special, Hurt, Down, Rising, Sweep, Burst, Secret, Finisher, Launched, Stunned, Tired,
            Dragon, Wheel, Trapped, Eclipse, Sealed, Lifted, Reeling, Knocked, Frozen, Rooted, IceLift, Pulled, Volley, Orbit };
constexpr int rate = 60, countdown = 2 * rate, endTick = countdown + 90 * rate;
constexpr int pressureLimit = 4, pressureWindow = rate * 3 / 4, fatigueTicks = rate / 2;
constexpr int intermission = 90, fighterCount = 7, keyMask = (Ultimate << 1) - 1;

// Lock the highest common ruleset before the first rollback frame.
enum class HammerKit { Off, Original, Aligned };
constexpr int hammerCenter = 153, hammerRadius = 25, bodyRadius = 32;
constexpr int hammerReach = hammerCenter + hammerRadius + bodyRadius;
constexpr int hammerVariantReach = 122 + hammerRadius + bodyRadius;
struct Fighter {
    int id = 0, x = 0, y = 0, vy = 0, dir = 1, hp = 0;
    int pose = Idle, age = 0, cool = 0, orb = -1, orbDir = 1;
    int held = 0, pressed = 0, lastInput = 0, hit = -1, damage = 0;
    int buffered = 0, expires = 0, ack = 0;
    int rage = 0, altCool = 0, orbSlot = 0, orbDamage = 0;
    int buff = 0, buffLeft = 0, lock = 0, resist = 0;
    int pressure = 0, pressureUntil = 0, fatigue = 0;
    int reversal = 0; // Signed expiry tick. Sign is the required forward direction.
    // Blaze uses signed steps for the two strings. Frost keeps a separate route.
    int chain = 0, linkUntil = 0, blow = 0;
    // Frost and Crag share the route index. Only Frost transmits the ice fields.
    int route = 0, orbY = 0, orbVy = 0, bounces = 0, touched = 0, returning = 0;
    int mark = 0, chill = 0, storm = 0, zone = 0, iced = 0;
    // Crag casts latch the form at startup. Destination belongs to the pulled fighter.
    int destination = 0, charged = 0, reflect = -1;
    int cragReach = 0; // zero selects the original unarmed fighter
    bool connected = false, blocked = false;
};

class Match {
    friend class Timeline;
public:
    Match(int first, int second, std::uint32_t seed = 0, HammerKit hammers = HammerKit::Aligned);
    void input(int seat, int keys, int sequence = 0);
    void step();
    Json::Value view() const;
    bool over() const { return winner != -2; }
    int ticks() const { return tick; }
private:
    std::array<Fighter,2> fighters;
    std::array<int,2> score{};
    // tick never resets: the room clock and old-frame rejection use this counter.
    int tick = 0, winner = -2, roundTick = 0, roundWinner = -2, draws = 0;
    int nextRound = 0;
    HammerKit hammerKit;
    std::uint32_t strikeSeed;
    void resetRound(int first, int second);
    void move(Fighter& f, int facing);
};
}

#include <deque>
#include <vector>

namespace arena {
// Tick t is the state after t steps. Inputs stamped t act on step t+1.
// Retain both seats' ordered edges so a tap and release cannot cancel out.
class Timeline {
public:
    static constexpr int window = 8;
    Timeline(int a, int b, std::uint32_t seed = 0, HammerKit hammers = HammerKit::Aligned);
    bool input(int seat, int keys, int sequence, int at);
    // Fast copies cannot skip an unconfirmed press or release. A gap is
    // repaired by the reliable stream, which also carries every input.
    int roundStart() const { return ticks()-current.roundTick; }
    bool canExpedite(int seat, int seq, int at) const {
        return seq == lastSeq[seat] % 2147483647 + 1 &&
               at >= history.front().before.ticks() && at <= ticks()+window;
    }
    void step();
    Json::Value view(bool rollback = false) const;
    bool over() const { return current.over(); }
    int ticks() const { return current.ticks(); }
private:
    struct Edge { int seat, keys, seq; };
    struct Frame { Match before; std::vector<Edge> inputs; };
    Match current;
    std::deque<Frame> history;
    std::array<int,2> lastAt{}, lastSeq{};
};
}
