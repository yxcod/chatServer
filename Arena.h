#pragma once
#include <array>
#include <vector>
#include <cstdint>
#include <json/json.h>

namespace arena {
enum Key { Left=1, Right=2, LegacyGuard=4, Jump=8, Strike=16, Skill=32, Up=64, Low=128, Alt=256, Ultimate=512 };
enum Pose { Idle, Walk, Block, Air, Punch, Kick, Special, Hurt, Down, Rising, Sweep, Burst, Secret, Finisher, Launched, Stunned, Tired,
            Dragon, Wheel, Trapped, Eclipse, Sealed, Lifted, Reeling, Knocked, Frozen, Rooted, IceLift, Pulled, Volley, Orbit, Counter, Stake, Judgment, Shove,
            YieldPalm, Transfer, Dive, Karma, Gather, Riposte, Heaven, ThrowPalm, FallPalm, BreakPalm, Drink, Lean, DrawBack, Ghost, CrossCut, Moon, Split, Plunge, Petals, Suspended, BellBreak, Flurry, Exchange, SilkNet, Theatre, Ensnared };
constexpr int rate = 60, countdown = 2 * rate, endTick = countdown + 90 * rate;
constexpr int pressureLimit = 4, pressureWindow = rate * 3 / 4, fatigueTicks = rate / 2;
constexpr int intermission = 90, fighterCount = 11, keyMask = (Ultimate << 1) - 1;
// Slot 6 belongs to archived games. Do not renumber saved matches or packets.
constexpr bool selectable(int id) { return id >= 0 && id < fighterCount && id != 6; }

// Lock the highest common ruleset before the first rollback frame.
enum class HammerKit { Off, Original, Aligned };
constexpr int hammerCenter = 153, hammerRadius = 25, bodyRadius = 32;
constexpr int hammerReach = hammerCenter + hammerRadius + bodyRadius;
constexpr int hammerVariantReach = 122 + hammerRadius + bodyRadius;
struct Swallow {
    int x = -1, y = 0, age = 0, hit = 0; // Negative age is the return flight.
};
// Optional render metadata, never consulted by damage or control rules.
enum class Impact { Basic, Periodic, Skill, Ultimate, Critical };
struct SoundWave { int x, dir, kind, left; };
struct WaterBlade { int slot, age, x, y, vx, vy; };
struct VoltShot { int x, dir, kind, damage; };
struct Fighter {
    int id = 0, x = 0, y = 0, vy = 0, dir = 1, hp = 0;
    int pose = Idle, age = 0, cool = 0, orb = -1, orbDir = 1;
    Impact impact = Impact::Basic;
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
    int thread = 0, dollX = -1;
    int bells = 0, bellFade = 0, ringPower = 0, kicks = 0, tether = 0, pullTo = 0;
    int wine = 0, wineLeft = 0, leanCool = 0, recut = 0, originX = 0, shadowTick = 0, waveX = 0, waveDir = 0, waveLeft = 0;
    std::vector<WaterBlade> blades;
    int bladeMask = 0, bladeHit = -1;
    bool monkKit = false;
    int zen = 0, fadeZen = 0, perfect = 0, rest = 0, karma = 0;
    int borrow = 0, redirect = 0, focus = 0, bead = -1, beadDir = 0;
    int range = 0, beadPower = 0, cage = 0, mirrorX = -1, mirrorDir = 0;
    int mirrorDamage = 0, palmX = 0, palm = 0, palmPower = 0;
    bool voltKit = false;
    int shock = 0, cells = 0, decay = 0, amped = 0, repeat = 0;
    int rodX = 0, rod = 0, detonate = 0, aim = 0, bolt = 0, force = 0, parry = 0;
    int barrierX = 0, barrier = 0;
    std::vector<VoltShot> shots;
    bool jadeKit = false;
    int crossFrom = -1, crossTick = -1; // Jade normal confirm, independent of the dash recast.
    int slip = 0, echo = 0, gust = 0, birdDir = 1;
    std::array<Swallow,2> birds{};
    // Mengli owns the marks on the opposite fighter, including in mirror matches.
    int phrase = 0, phraseUntil = 0, ward = 0, echoX = 0, echoLeft = 0;
    int fieldX = 0, fieldLeft = 0, offense = 0, charge = 0, shotWait = 0;
    int land = 0, stacks = 0, markTicks = 0;
    std::vector<SoundWave> waves;
    bool connected = false, blocked = false;
};

class Match {
    friend class Timeline;
public:
    Match(int first, int second, std::uint32_t seed = 0, HammerKit hammers = HammerKit::Aligned, bool jade = true, bool volt = true, bool monk = true);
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
    bool enableJade, enableVolt, enableMonk;
    std::uint32_t strikeSeed;
    void resetRound(int first, int second);
    void move(Fighter& f, int facing);
};
}

#include <deque>

namespace arena {
// Tick t is the state after t steps. Inputs stamped t act on step t+1.
// Retain both seats' ordered edges so a tap and release cannot cancel out.
class Timeline {
public:
    static constexpr int window = 8;
    Timeline(int a, int b, std::uint32_t seed = 0, HammerKit hammers = HammerKit::Aligned, bool jade = true, bool volt = true, bool monk = true);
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
