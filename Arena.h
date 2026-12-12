#pragma once
#include <array>
#include <json/json.h>

namespace arena {
enum Key { Left=1, Right=2, Guard=4, Jump=8, Strike=16, Skill=32, Up=64, Low=128 };
enum Pose { Idle, Walk, Block, Air, Punch, Kick, Special, Hurt, Down, Rising, Sweep };
constexpr int rate = 60, countdown = 2 * rate, endTick = countdown + 60 * rate;
constexpr int intermission = 90;

struct Fighter {
    int id = 0, x = 0, y = 0, vy = 0, dir = 1, hp = 100;
    int pose = Idle, age = 0, cool = 0, orb = -1, orbDir = 1;
    int held = 0, pressed = 0, lastInput = 0, hit = -1, damage = 0;
    int buffered = 0, expires = 0;
    bool connected = false;
};

class Match {
public:
    Match(int first, int second);
    void input(int seat, int keys);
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
    void resetRound(int first, int second);
    void move(Fighter& f, int facing);
};
}
