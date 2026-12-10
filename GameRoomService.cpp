#include "GameRoomService.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
struct Seat { std::string user; bool ready = false; };

struct Rules {
    int seats;
    // Return an error key on rejection, otherwise update the game-specific state.
    std::string (*apply)(Json::Value&, int, const Json::Value&, bool&);
};

std::string gomoku(Json::Value& state, int seat, const Json::Value& input, bool& over) {
    auto& moves = state["moves"];
    if (static_cast<int>(moves.size() % 2) != seat) return "turn";
    if (input["kind"] != "place" || !input["x"].isInt() || !input["y"].isInt()) return "invalid";
    const int x = input["x"].asInt(), y = input["y"].asInt();
    auto inside = [](int a, int b) { return a >= 0 && b >= 0 && a < 15 && b < 15; };
    if (!inside(x,y)) return "invalid";
    std::array<int,225> board{};
    for (Json::ArrayIndex i = 0; i < moves.size(); ++i)
        board[moves[i]["y"].asInt()*15 + moves[i]["x"].asInt()] = 1 + i % 2;
    if (board[y*15+x]) return "occupied";
    Json::Value move;
    move["x"] = x;
    move["y"] = y;
    moves.append(move);
    for (auto d : {std::pair<int,int>{1,0}, {0,1}, {1,1}, {1,-1}}) {
        int count = 1;
        for (int sign : {-1,1}) {
            int a = x + sign*d.first, b = y + sign*d.second;
            while (inside(a,b) && board[b*15+a] == seat+1) {
                ++count;
                a += sign*d.first;
                b += sign*d.second;
            }
        }
        if (count >= 5) {
            state["winnerSeat"] = seat;
            over = true;
            break;
        }
    }
    if (moves.size() == board.size()) over = true;
    return {};
}
const std::unordered_map<std::string, Rules> catalog{{"gomoku", {2, gomoku}}};

struct Room {
    std::string id, game, phase = "waiting";
    int revision = 1;
    std::vector<Seat> players;
    Json::Value state{Json::objectValue};
    Json::Value chat{Json::arrayValue};
    Clock::time_point touched = Clock::now();

    bool active() const { return phase == "waiting" || phase == "playing"; }
    Json::Value snapshot(bool detail) const {
        Json::Value out;
        out["roomId"] = id;
        out["game"] = game;
        out["phase"] = phase;
        out["revision"] = revision;
        out["capacity"] = catalog.at(game).seats;
        out["count"] = static_cast<int>(players.size());
        if (detail) {
            out["players"] = Json::arrayValue;
            for (const auto& seat : players) {
                Json::Value p;
                p["user"] = seat.user;
                p["ready"] = seat.ready;
                out["players"].append(p);
            }
            out["state"] = state;
            out["chat"] = chat;
        }
        return out;
    }
};
std::mutex roomMutex;
std::unordered_map<std::string, Room> rooms;
bool expired(const Room& room) { return Clock::now()-room.touched > std::chrono::hours(24); }
}

GameRoomResult handleGameRoom(const std::string& user, const Json::Value& q,
                              const std::function<std::string()>& newId) {
    GameRoomResult result;
    auto& reply = result.reply;
    reply["type"] = "gameReply";
    if (!q.isObject() || !q["requestId"].isString() || q["requestId"].asString().size() > 100)
        return result;
    reply["requestId"] = q["requestId"];
    auto fail = [&](const char* code) { reply["error"] = code; return result; };
    if (user.empty() || !q["op"].isString()) return fail("invalid");
    const auto op = q["op"].asString();
    std::lock_guard<std::mutex> guard(roomMutex);
    std::string id = q["roomId"].isString() ? q["roomId"].asString() : "";
    bool changed = false;
    if (op == "create") {
        if (!q["game"].isString() || !catalog.count(q["game"].asString())) return fail("unknown_game");
        for (auto it = rooms.begin(); it != rooms.end();) {
            if (expired(it->second)) { it = rooms.erase(it); continue; }
            const auto& r = it->second;
            if (r.active() && r.players.front().user == user) {
                if (r.game != q["game"].asString()) return fail("busy");
                reply["room"] = r.snapshot(true);
                return result;
            }
            ++it;
        }
        if (rooms.size() >= 8192) return fail("busy");
        id = newId();
        Room r;
        r.id = id;
        r.game = q["game"].asString();
        r.players.push_back({user});
        if (!rooms.emplace(id,std::move(r)).second) return fail("busy");
        changed = true;
    }
    auto it = rooms.find(id);
    if (it == rooms.end() || expired(it->second)) return fail("expired");
    auto& r = it->second;
    const auto& rules = catalog.at(r.game);
    auto member = std::find_if(r.players.begin(),r.players.end(),[&](const Seat& p){return p.user == user;});
    if (op == "summary") { reply["room"] = r.snapshot(false); return result; }
    if (op == "join" && member == r.players.end()) {
        if (!r.active()) return fail("ended");
        if (static_cast<int>(r.players.size()) >= rules.seats) return fail("full");
        r.players.push_back({user});
        changed = true;
    } else if (member == r.players.end()) {
        return fail("not_member");
    } else if (op == "ready") {
        if (r.phase != "waiting") return fail("phase");
        if (!member->ready) { member->ready = true; changed = true; }
        if (static_cast<int>(r.players.size()) == rules.seats &&
            std::all_of(r.players.begin(), r.players.end(), [](const Seat& s){return s.ready;}))
            r.phase = "playing";
    } else if (op == "action") {
        if (r.phase != "playing") return fail("phase");
        if (q["revision"] != r.revision) return fail("stale");
        if (!q["action"].isObject()) return fail("invalid");
        bool over = false;
        const auto error = rules.apply(r.state, static_cast<int>(member-r.players.begin()), q["action"], over);
        if (!error.empty()) return fail(error.c_str());
        if (over) r.phase = "finished";
        changed = true;
    } else if (op == "say") {
        if (!r.active() || !q["text"].isString()) return fail("phase");
        const auto text = q["text"].asString();
        if (text.empty() || text.size() > 1024) return fail("invalid");
        Json::Value entry;
        entry["user"] = user;
        entry["text"] = text;
        if (r.chat.size() >= 30) {
            Json::Value oldest;
            r.chat.removeIndex(0, &oldest);
        }
        r.chat.append(entry);
        changed = true;
    } else if (op == "leave") {
        if (r.phase == "playing" || (r.phase == "waiting" && member == r.players.begin())) r.phase = "closed";
        if (r.phase == "waiting") r.players.erase(member);
        changed = true;
    } else if (op != "create" && op != "join" && op != "sync") {
        return fail("invalid");
    }
    if (r.active() || changed) r.touched = Clock::now();
    if (changed) ++r.revision;
    reply["room"] = r.snapshot(true);
    if (changed) {
        result.update["type"] = "gameUpdate";
        result.update["room"] = reply["room"];
        for (const auto& p : r.players) result.recipients.insert(p.user);
    }
    return result;
}
