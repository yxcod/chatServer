#pragma once
#include <array>
#include <json/json.h>

namespace arena {
enum Key { Left=1, Right=2, Guard=4, Jump=8, Strike=16, Skill=32 };
enum Pose { Idle, Walk, Block, Air, Punch, Kick, Special, Hurt, Down };
constexpr int rate = 30, countdown = 90, endTick = countdown + 60 * rate;

struct Fighter {
    int id = 0, x = 0, y = 0, vy = 0, dir = 1, hp = 100;
    int pose = Idle, age = 0, cool = 0, orb = -1, orbDir = 1;
    int held = 0, pressed = 0, lastInput = 0, hit = -1, damage = 0;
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
    int tick = 0, winner = -2;
    void move(Fighter& f, int facing);
};
}
