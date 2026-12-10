#include "XiangqiRules.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

namespace {
using Board = std::array<int, 90>;
enum Piece { king = 1, guard, elephant, horse, rook, cannon, pawn };
int sign(int n) { return (n > 0) - (n < 0); }
Board start() {
    Board board{};
    const int back[] = {rook, horse, elephant, guard, king, guard, elephant, horse, rook};
    for (int x = 0; x < 9; ++x) {
        board[x] = -back[x]; board[81+x] = back[x];
        if (x % 2 == 0) { board[27+x] = -pawn; board[54+x] = pawn; }
    }
    board[19] = board[25] = -cannon; board[64] = board[70] = cannon;
    return board;
}
bool reaches(const Board& b, int from, int to) {
    const int piece = b[from], side = sign(piece), x = from%9, y = from/9;
    const int nx = to%9, ny = to/9, dx = nx-x, dy = ny-y;
    const int ax = std::abs(dx), ay = std::abs(dy);
    if (from == to || !piece || sign(b[to]) == side) return false;
    const bool palace = nx >= 3 && nx <= 5 && (side > 0 ? ny >= 7 : ny <= 2);
    switch (std::abs(piece)) {
    case king:
        if (palace && ax+ay == 1) return true;
        if (dx != 0 || b[to] != -side*king) return false;
        break;
    case guard: return palace && ax == 1 && ay == 1;
    case elephant: return ax == 2 && ay == 2 && (side > 0 ? ny >= 5 : ny <= 4) && b[(from+to)/2] == 0;
    case horse: return ax*ay == 2 && b[from + (ax == 2 ? sign(dx) : 9*sign(dy))] == 0;
    case pawn: return (dx == 0 && dy == -side) || (dy == 0 && ax == 1 && (side > 0 ? y <= 4 : y >= 5));
    default: if (dx && dy) return false;
    }
    int screens = 0;
    const int step = sign(dx) + 9*sign(dy);
    for (int i = from+step; i != to; i += step) if (b[i]) ++screens;
    return screens == (std::abs(piece) == cannon && b[to] ? 1 : 0);
}
bool inCheck(const Board& b, int side) {
    auto k = std::find(b.begin(), b.end(), side*king);
    if (k == b.end()) return true;
    for (int i = 0; i < 90; ++i)
        if (sign(b[i]) == -side && reaches(b,i,static_cast<int>(k-b.begin()))) return true;
    return false;
}
bool legal(const Board& b, int side, int from, int to) {
    if (sign(b[from]) != side || std::abs(b[to]) == king || !reaches(b,from,to)) return false;
    Board next = b; next[to] = next[from]; next[from] = 0;
    return !inCheck(next,side);
}
bool hasReply(const Board& b, int side) {
    for (int from = 0; from < 90; ++from) if (sign(b[from]) == side)
        for (int to = 0; to < 90; ++to) if (legal(b,side,from,to)) return true;
    return false;
}
}
std::string applyXiangqi(Json::Value& state, int seat, const Json::Value& action, bool& over) {
    auto& moves = state["moves"];
    if (static_cast<int>(moves.size()%2) != seat) return "turn";
    if (action["kind"] != "move" || !action["from"].isInt() || !action["to"].isInt()) return "invalid";
    const int from = action["from"].asInt(), to = action["to"].asInt(), side = seat ? -1 : 1;
    if (from < 0 || from >= 90 || to < 0 || to >= 90) return "invalid";
    Board board = start();
    for (const auto& m : moves) {
        const int f = m["from"].asInt(), t = m["to"].asInt();
        board[t] = board[f]; board[f] = 0;
    }
    if (!legal(board,side,from,to)) return "illegal_move";
    const bool capture = board[to] != 0;
    board[to] = board[from]; board[from] = 0;
    const bool check = inCheck(board,-side);
    Json::Value move;
    move["from"] = from; move["to"] = to; move["check"] = check;
    move["capture"] = capture; moves.append(move);
    if (!hasReply(board,-side)) {
        state["winnerSeat"] = seat; state["ending"] = check ? "mate" : "stalemate"; over = true;
        return {};
    }
    // Look back only as far as the last capture (or the 120-ply quiet limit).
    Board previous = board;
    int repeats = 1, quiet = 0;
    bool allChecks[] = {true,true};
    for (int i = static_cast<int>(moves.size())-1; i >= 0 && quiet < 120; --i) {
        const auto& m = moves[i];
        if (m["capture"].asBool()) break;
        const int f = m["from"].asInt(), t = m["to"].asInt();
        previous[f] = previous[t]; previous[t] = 0;
        ++quiet;
        allChecks[i%2] = allChecks[i%2] && m["check"].asBool();
        if (quiet%2 == 0 && previous == board && ++repeats == 3) {
            over = true;
            if (allChecks[0] != allChecks[1]) {
                state["winnerSeat"] = allChecks[0] ? 1 : 0; state["ending"] = "perpetual";
            } else state["ending"] = "repetition";
            break;
        }
    }
    if (!over && quiet == 120) { over = true; state["ending"] = "quiet"; }
    return {};
}
