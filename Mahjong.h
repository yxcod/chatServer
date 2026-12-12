#pragma once
#include <json/json.h>
#include <array>
#include <string>
#include <vector>

namespace mahjong {
using Tiles = std::vector<int>;
bool wins(const Tiles& tiles);

class Table {
public:
    void start();
    bool play(int seat, const Json::Value& action);
    Json::Value view(int seat) const;
    bool finished() const { return winner != -1; }
    int actor() const { return turn; }
    bool responding() const { return source >= 0; }
    void timeout();
private:
    Tiles wall;
    std::array<Tiles,4> hands, rivers;
    std::array<Json::Value,4> melds;
    std::array<bool,4> passed{};
    int turn = 0, source = -1, offered = -1, winner = -1, step = 0;
    bool upgrading = false, supplement = false, hasDrawn = true;
    Json::Value choices, last, result;
    void draw(int seat, bool afterKong = false);
    void respond();
    void settle(int seat);
    void record(int seat, const std::string& kind, int tile);
};
}
