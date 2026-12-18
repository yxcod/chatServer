#include "GameRoomService.h"
#include "XiangqiRules.h"
#include "Mahjong.h"
#include "Arena.h"
#include <memory>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
struct Seat { std::string user; bool ready = false; bool supportsUndo = false; int fighter = 0; bool arenaStream = false; bool rollback = false; arena::HammerKit hammers = arena::HammerKit::Off; bool jade = false; bool music = false; bool volt = false; bool monk = false; bool shen = false; bool ling = false; bool qian = false; };

arena::HammerKit hammerKit(const Json::Value& q) {
    if (q["arenaHammers"] != 1) return arena::HammerKit::Off;
    return q["arenaHammerRange"] == 1 ? arena::HammerKit::Aligned : arena::HammerKit::Original;
}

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
    const int size = state.get("size", 15).asInt();
    auto inside = [size](int a, int b) { return a >= 0 && b >= 0 && a < size && b < size; };
    if (!inside(x,y)) return "invalid";
    std::vector<int> board(size * size);
    for (Json::ArrayIndex i = 0; i < moves.size(); ++i)
        board[moves[i]["y"].asInt()*size + moves[i]["x"].asInt()] = 1 + i % 2;
    if (board[y*size+x]) return "occupied";
    Json::Value move;
    move["x"] = x;
    move["y"] = y;
    moves.append(move);
    for (auto d : {std::pair<int,int>{1,0}, {0,1}, {1,1}, {1,-1}}) {
        int count = 1;
        for (int sign : {-1,1}) {
            int a = x + sign*d.first, b = y + sign*d.second;
            while (inside(a,b) && board[b*size+a] == seat+1) {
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
const std::unordered_map<std::string, Rules> catalog{{"gomoku", {2, gomoku}}, {"xiangqi", {2, applyXiangqi}}, {"mahjong", {4, nullptr}}, {"arena", {2, nullptr}}};

struct Room {
    std::string id, game, phase = "waiting";
    int revision = 1;
    std::vector<Seat> players;
    std::unique_ptr<mahjong::Table> table;
    std::unique_ptr<arena::Timeline> match;
    int lastFrame = -2;
    int nextBroadcast = 0, broadcastPeriod = 2;
    bool inputChanged = false;
    // Short leases restore normal relay cadence even after an unclean disconnect.
    std::array<Clock::time_point,2> peerUntil{};
    std::array<Clock::time_point,2> signalStart{};
    std::array<int,2> signalCount{};
    bool rollback() const {
        return players.size() == 2 && players[0].rollback && players[1].rollback;
    }
    Json::Value state{Json::objectValue};
    Json::Value chat{Json::arrayValue};
    Clock::time_point touched = Clock::now();

    Clock::time_point pickDeadline{};
    void startFight(GameRoomResult& result) {
        for (auto& seat : players) seat.ready = true;
        pickDeadline = {};
        match = std::make_unique<arena::Timeline>(players[0].fighter, players[1].fighter,
                                                  0, (std::min)(players[0].hammers, players[1].hammers),
                                                  players[0].jade && players[1].jade,
                                                  players[0].volt && players[1].volt,
                                                  players[0].monk && players[1].monk);
        state = match->view(rollback());
        state["allowUndo"] = players[0].supportsUndo && players[1].supportsUndo;
        phase = "playing";
        turnStart = Clock::now();
        result.startArena = id;
    }
    Clock::time_point turnStart;
    Json::Int64 elapsed() const {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-turnStart).count();
    }
    bool qianEnabled() const {
        return players.size()==2 && players[0].qian && players[1].qian;
    }
    bool lingEnabled() const {
        return players.size()==2 && players[0].ling && players[1].ling;
    }
    bool shenEnabled() const {
        return players.size()==2 && players[0].shen && players[1].shen;
    }
    bool musicEnabled() const {
        return players.size() == 2 && players[0].music && players[1].music;
    }
    bool active() const { return phase == "waiting" || phase == "playing"; }
    Json::Value snapshot(const std::string& viewer) const {
        Json::Value out;
        out["roomId"] = id;
        out["game"] = game;
        out["phase"] = phase;
        out["revision"] = revision;
        out["capacity"] = catalog.at(game).seats;
        out["count"] = static_cast<int>(players.size());
        auto who = std::find_if(players.begin(),players.end(),
            [&](const Seat& seat){ return seat.user == viewer; });
        if (who != players.end()) {
            if (phase == "waiting" && pickDeadline != Clock::time_point{}) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(pickDeadline-Clock::now());
                out["pickRemainingMs"] = static_cast<int>(std::max<std::chrono::milliseconds>(
                    left, std::chrono::milliseconds::zero()).count());
            }
            if (game == "arena" && qianEnabled()) out["arenaQian"]=1;
            if (game == "arena" && lingEnabled()) out["arenaLing"]=1;
            if (game == "arena" && shenEnabled()) out["arenaShen"]=2;
            if (game == "arena" && musicEnabled()) out["arenaMusic"] = 2;
            out["players"] = Json::arrayValue;
            for (const auto& seat : players) {
                Json::Value p;
                p["user"] = seat.user;
                p["ready"] = seat.ready;
                if (game == "arena") p["fighter"] = seat.fighter;
                out["players"].append(p);
            }
            out["state"] = table ? table->view(static_cast<int>(who-players.begin())) : state;
            if (table && state.isMember("leftBy")) {
                out["state"]["leftBy"] = state["leftBy"];
                out["state"]["started"] = true;
            }
            if (phase == "playing") {
                out["state"]["elapsedMs"] = state.isMember("undo") ?
                    state["undo"]["pausedMs"] : Json::Value(elapsed());
            }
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
                reply["room"] = r.snapshot(user);
                return result;
            }
            ++it;
        }
        if (rooms.size() >= 8192) return fail("busy");
        id = newId();
        Room r;
        r.id = id;
        r.game = q["game"].asString();
        if (r.game == "gomoku") {
            r.state["size"] = 15;
        }
        r.state["rulesVersion"] = 2;
        r.players.push_back({user});
        if (!rooms.emplace(id,std::move(r)).second) return fail("busy");
        changed = true;
    }
    auto it = rooms.find(id);
    if (it == rooms.end() || expired(it->second)) return fail("expired");
    auto& r = it->second;
    const auto& rules = catalog.at(r.game);
    auto member = std::find_if(r.players.begin(),r.players.end(),[&](const Seat& p){return p.user == user;});
    if (r.game == "arena" && r.phase == "waiting" && member != r.players.end() &&
        (op == "create" || op == "join" || op == "sync" || op == "fighter" || op == "ready")) {
        member->hammers = hammerKit(q);
        if (q["arenaMusic"] != 2 && std::any_of(r.players.begin(), r.players.end(),
            [](const Seat& p){ return p.fighter == 7; })) return fail("update_client");
        if(q["arenaShen"] != 2 && std::any_of(r.players.begin(),r.players.end(),
            [](const Seat& p){ return p.fighter==8; })) return fail("update_client");
        if(q["arenaLing"] != 1 && std::any_of(r.players.begin(),r.players.end(),
            [](const Seat& p){ return p.fighter==9; })) return fail("update_client");
        if(q["arenaQian"] != 1 && std::any_of(r.players.begin(),r.players.end(),
            [](const Seat& p){ return p.fighter==10; })) return fail("update_client");
        member->qian=q["arenaQian"]==1;
        member->ling=q["arenaLing"]==1;
        member->shen=q["arenaShen"]==2;
        member->music = q["arenaMusic"] == 2;
        member->jade = q["arenaJade"] == 3;
        member->volt = q["arenaVolt"] == 2;
        member->monk = q["arenaMonk"] == 1;
    }
    if (op == "summary") { reply["room"] = r.snapshot(""); return result; }
    if (op == "join" && member == r.players.end()) {
        if (!r.active()) return fail("ended");
        if (static_cast<int>(r.players.size()) >= rules.seats) return fail("full");
        r.players.push_back({user});
        if (r.game == "arena") {
            r.players.back().hammers = hammerKit(q);
            r.players.back().jade = q["arenaJade"] == 3;
            r.players.back().volt = q["arenaVolt"] == 2;
            r.players.back().monk = q["arenaMonk"] == 1;
            r.players.back().qian=q["arenaQian"]==1;
            r.players.back().ling=q["arenaLing"]==1;
            r.players.back().shen=q["arenaShen"]==2;
            r.players.back().music = q["arenaMusic"] == 2;
            // Skip retired IDs even when the selection deadline auto-locks.
            const int limit = !r.musicEnabled() ? 7 : !r.shenEnabled() ? 8 :
                !r.lingEnabled() ? 9 : !r.qianEnabled() ? 10 : arena::fighterCount;
            int next = r.players.front().fighter;
            do { next = (next + 1) % limit; } while (!arena::selectable(next));
            r.players.back().fighter = next;
            r.pickDeadline = Clock::now() + std::chrono::seconds(60);
            result.pickDeadline = r.pickDeadline;
        }
        changed = true;
    } else if (member == r.players.end()) {
        return fail("not_member");
    } else if (r.pickDeadline != Clock::time_point{} && Clock::now() >= r.pickDeadline &&
               (op == "fighter" || op == "ready" || op == "sync")) {
        // A delayed timer cannot let a late selection change the match.
        r.startFight(result);
        changed = true;
    } else if (r.table && r.phase == "playing" && (op == "sync" || op == "action") &&
               r.elapsed() >= (r.table->responding() ? 10000 : 30000)) {
        r.table->timeout();
        r.turnStart = Clock::now();
        if (r.table->finished()) r.phase = "finished";
        changed = true;
    } else if (op == "fighter") {
        if (r.game != "arena" || r.phase != "waiting" || member->ready) return fail("phase");
        if (!q["fighter"].isInt() || !arena::selectable(q["fighter"].asInt()))
            return fail("invalid");
        if ((q["fighter"] == 10 && !r.qianEnabled()) || (q["fighter"] == 9 && !r.lingEnabled()) || (q["fighter"] == 8 && !r.shenEnabled()) || (q["fighter"] == 7 && !r.musicEnabled())) return fail("update_client");
        changed = member->fighter != q["fighter"].asInt();
        member->fighter = q["fighter"].asInt();
    } else if (op == "boardSize") {
        if (r.game != "gomoku" || r.phase != "waiting" || member != r.players.begin()) return fail("phase");
        if (!q["size"].isInt()) return fail("invalid");
        const auto size = q["size"].asInt();
        if (size != 13 && size != 15 && size != 19) return fail("invalid");
        if (size != r.state["size"].asInt()) {
            r.state["size"] = size;
            for (auto& p : r.players) p.ready = false;
            changed = true;
        }
    } else if (op == "ready") {
        if (r.phase != "waiting") return fail("phase");
        if (r.game == "gomoku" && r.state["size"] != 15 && q["rulesVersion"] != 2) return fail("update_client");
        if (!member->ready) {
            // Lock the final tap atomically even if a previous preview is still in flight.
            if (r.game == "arena" && q.isMember("fighter")) {
                if (!q["fighter"].isInt() || !arena::selectable(q["fighter"].asInt())) return fail("invalid");
                if ((q["fighter"] == 10 && !r.qianEnabled()) || (q["fighter"] == 9 && !r.lingEnabled()) || (q["fighter"] == 8 && !r.shenEnabled()) || (q["fighter"] == 7 && !r.musicEnabled())) return fail("update_client");
                member->fighter = q["fighter"].asInt();
            }
            member->ready = true;
            member->supportsUndo = q["rulesVersion"] == 2;
            if (r.game == "arena") {
                member->arenaStream = q["arenaStream"] == 1;
                member->rollback = q["rollback"] == 1;
            }
            changed = true;
        }
        if (static_cast<int>(r.players.size()) == rules.seats &&
            std::all_of(r.players.begin(), r.players.end(), [](const Seat& s){return s.ready;})) {
            if (r.game == "mahjong") {
                r.table = std::make_unique<mahjong::Table>();
                r.table->start();
            }
            if (r.game == "arena") {
                r.startFight(result);
            } else {
                r.phase = "playing";
                r.turnStart = Clock::now();
                r.state["allowUndo"] =
                    std::all_of(r.players.begin(), r.players.end(), [](const Seat& s){return s.supportsUndo;});
            }
        }
    } else if (op == "undoRequest" || op == "undoAnswer") {
        if (r.table || r.match || r.phase != "playing" || !r.state["allowUndo"].asBool()) return fail("phase");
        auto& state = r.state;
        auto& moves = state["moves"];
        const int seat = static_cast<int>(member-r.players.begin());
        if (op == "undoRequest") {
            if (q["revision"] != r.revision) return fail("stale");
            if (state.isMember("undo")) return fail("pending");
            const int count = static_cast<int>(moves.size());
            const int keep = count - ((count % 2 == seat) ? 2 : 1);
            if (keep < 0) return fail("no_move");
            Json::Value undo;
            undo["id"] = r.revision + 1;
            undo["seat"] = seat;
            undo["keep"] = keep;
            undo["pausedMs"] = r.elapsed();
            state["undo"] = undo;
            state.removeMember("undoResult");
        } else {
            const auto undo = state.get("undo", Json::nullValue);
            if (!undo.isObject() || q["undoId"] != undo["id"]) return fail("stale");
            if (!q["accept"].isBool()) return fail("invalid");
            const bool accept = q["accept"].asBool();
            if (accept && undo["seat"] == seat) return fail("not_opponent");
            if (accept) moves.resize(undo["keep"].asUInt());
            r.turnStart = Clock::now();
            if (!accept) r.turnStart -= std::chrono::milliseconds(undo["pausedMs"].asInt64());
            Json::Value result;
            result["id"] = undo["id"];
            result["seat"] = undo["seat"];
            result["status"] = accept ? "accepted" : undo["seat"] == seat ? "cancelled" : "rejected";
            state["undoResult"] = result;
            state.removeMember("undo");
        }
        changed = true;
    } else if (op == "action" && r.table) {
        if (r.phase != "playing") return fail("phase");
        if (q["revision"] != r.revision) return fail("stale");
        if (!r.table->play(static_cast<int>(member-r.players.begin()), q["action"]))
            return fail("invalid");
        r.turnStart = Clock::now();
        if (r.table->finished()) r.phase = "finished";
        changed = true;
    } else if (op == "action") {
        if (r.match) return fail("phase");
        if (r.phase != "playing") return fail("phase");
        if (q["revision"] != r.revision) return fail("stale");
        if (!q["action"].isObject()) return fail("invalid");
        if (r.state.isMember("undo")) return fail("pending");
        bool over = false;
        const auto error = rules.apply(r.state, static_cast<int>(member-r.players.begin()), q["action"], over);
        if (!error.empty()) return fail(error.c_str());
        auto& moves = r.state["moves"];
        moves[moves.size()-1]["ms"] = r.elapsed();
        r.turnStart = Clock::now();
        if (over) r.phase = "finished";
        changed = true;
    } else if (op == "say") {
        if (!r.active() || !q["text"].isString()) return fail("phase");
        const auto text = q["text"].asString();
        if (text.empty() || text.size() > 1024) return fail("invalid");
        Json::Value entry;
        entry["id"] = r.revision + 1;
        entry["user"] = user;
        entry["text"] = text;
        if (r.chat.size() >= 30) {
            Json::Value oldest;
            r.chat.removeIndex(0, &oldest);
        }
        r.chat.append(entry);
        changed = true;
    } else if (op == "leave") {
        r.pickDeadline = {};
        if (r.phase == "playing" || (r.phase == "waiting" && member == r.players.begin())) {
            if (r.match) {
                r.state["winnerSeat"] = member == r.players.begin() ? 1 : 0;
                r.match.reset();
            }
            r.state["leftBy"] = user;
            r.state["started"] = r.phase == "playing";
            r.state.removeMember("undo");
            r.phase = "closed";
        }
        if (r.phase == "waiting") {
            r.players.erase(member);
            // A replacement peer may not understand Mengli.
            if (r.game == "arena" && r.players.front().fighter >= 7) {
                r.players.front().fighter = 0;
                r.players.front().ready = false;
            }
        }
        changed = true;
    } else if (op != "create" && op != "join" && op != "sync") {
        return fail("invalid");
    }
    // Negotiate only with a known room member. Old apps keep the object format.
    if (r.game == "arena" && r.active() && op == "sync") {
        member->arenaStream = q["arenaStream"] == 1;
        member->rollback = q["rollback"] == 1;
    }
    if (r.active() || changed) r.touched = Clock::now();
    if (changed) ++r.revision;
    reply["room"] = r.snapshot(user);
    if (changed && r.table) {
        for (const auto& seat : r.players) {
            auto& update = result.personalUpdates[seat.user];
            update["type"] = "gameUpdate";
            update["room"] = r.snapshot(seat.user);
        }
    } else if (changed) {
        result.update["type"] = "gameUpdate";
        // A guest who just left gets a public summary. Remaining seats still
        // need their private player list to invite the next opponent.
        result.update["room"] = op == "leave" && r.phase == "waiting"
            ? r.snapshot(r.players.front().user) : reply["room"];
        for (const auto& p : r.players) result.recipients.insert(p.user);
    }
    return result;
}

GameRoomResult finishArenaPick(const std::string& id, Clock::time_point deadline, Clock::time_point now) {
    GameRoomResult result;
    std::lock_guard<std::mutex> guard(roomMutex);
    const auto found = rooms.find(id);
    if (found == rooms.end()) return result;
    auto& room = found->second;
    // The original guest may have left and been replaced. Never start a
    // different selection or schedule a second battle loop for manual locks.
    if (room.game != "arena" || room.phase != "waiting" || room.players.size() != 2 ||
        deadline == Clock::time_point{} || room.pickDeadline != deadline) return result;
    if (now < deadline) {
        result.pickDeadline = deadline;
        return result;
    }
    room.startFight(result);
    ++room.revision;
    result.update["type"] = "gameUpdate";
    result.update["room"] = room.snapshot(room.players.front().user);
    for (const auto& seat : room.players) result.recipients.insert(seat.user);
    return result;
}

bool canUseGameRelay(const std::string& user, const std::string& roomId) {
    std::lock_guard<std::mutex> guard(roomMutex);
    const auto found = rooms.find(roomId);
    if (found == rooms.end() || user.empty()) return false;
    const auto& r = found->second;
    return r.phase == "playing" && r.match && r.players.size() == 2 &&
           (r.players[0].user == user || r.players[1].user == user);
}

GameRoomResult gameSignal(const std::string& user, const Json::Value& q) {
    GameRoomResult out;
    if (user.empty() || !q.isObject() || !q["roomId"].isString() ||
        !q["kind"].isString() || !q["data"].isString()) return out;
    const auto kind = q["kind"].asString();
    const auto data = q["data"].asString();
    if (data.size() > 12288 || (kind != "hello" && kind != "offer" &&
        kind != "answer" && kind != "ice" && kind != "failed" &&
        kind != "lease")) return out;
    std::lock_guard<std::mutex> guard(roomMutex);
    const auto it = rooms.find(q["roomId"].asString());
    if (it == rooms.end()) return out;
    auto& r = it->second;
    if (r.phase != "playing" || r.players.size() != 2 || !r.match || !r.rollback())
        return out;
    const int i = r.players[0].user == user ? 0 : r.players[1].user == user ? 1 : -1;
    if (i < 0 || (kind == "offer" && i != 0) || (kind == "answer" && i != 1)) return out;
    const auto now = Clock::now();
    if (now - r.signalStart[i] >= std::chrono::seconds(5)) {
        r.signalStart[i] = now;
        r.signalCount[i] = 0;
    }
    if (++r.signalCount[i] > 96) return out;
    if (kind == "lease") {
        r.peerUntil[i] = data == "on" ? now + std::chrono::seconds(3) : now;
        return out;
    }
    out.recipients.insert(r.players[1-i].user);
    out.update["type"] = "gameSignal";
    out.update["roomId"] = r.id;
    out.update["from"] = i;
    out.update["kind"] = kind;
    out.update["data"] = data;
    return out;
}

bool arenaInput(const std::string& user, const Json::Value& q, bool fast) {
    if (user.empty() || !q.isObject() || !q["roomId"].isString() || !q["keys"].isInt())
        return false;
    const int keys = q["keys"].asInt();
    if (q.isMember("seq") && (!q["seq"].isInt() || q["seq"].asInt() <= 0)) return false;
    const int seq = q.get("seq", 0).asInt();
    if (keys < 0 || keys > arena::keyMask || ((keys & arena::Up) && (keys & arena::Low))) return false;
    std::lock_guard<std::mutex> guard(roomMutex);
    const auto it = rooms.find(q["roomId"].asString());
    if (it == rooms.end()) return false;
    auto& room = it->second;
    if (!room.match || room.phase != "playing") return false;
    for (int i = 0; i < 2; ++i) {
        if (room.players[i].user != user) continue;
        if (q.isMember("at") && (!q["at"].isInt() || q["at"].asInt() < 0)) return false;
        // A delayed WebSocket duplicate must not land in the next round,
        // even if the other player has since downgraded the session.
        const bool duplicate = q["udpCopy"] == true && q.isMember("at");
        const int at = room.rollback() || duplicate ? q.get("at", -1).asInt() : -1;
        if (duplicate && at < room.match->roundStart()) return false;
        if (fast && (at < 0 || !room.match->canExpedite(i,seq,at))) return false;
        if (!room.match->input(i, keys, seq, at)) return false;
        room.inputChanged = true;
        return true;
    }
    return false;
}

namespace {
// A self-contained frame, independent of previous deliveries. Keep this field
// order in sync with fightersV1 in assets/games/arena/netcode.js.
// Full syncs and terminal room events always retain named fields.
Json::Value streamState(const Json::Value& state) {
    static constexpr const char* fields[] = {
        "id","x","y","dir","hp","maxHp","rage","canUlt","altCool","secretCool",
        "orbSlot","buff","buffLeft","resist","lock","pose","age","cool","orb",
        "orbDir","hit","damage","blocked","pressure","fatigue","ack","held",
        "lastInput","vy","connected","buffered","expires"
    };
    Json::Value out;
    for (const auto key : {"tick","round","roundTick","roundWinner","winnerSeat","score"})
        out[key] = state[key];
    if (state.isMember("replay")) out["replay"] = state["replay"];
    if (state.isMember("impact")) out["impact"] = state["impact"];
    if (state.isMember("strikes")) out["strikes"] = state["strikes"];
    if (state.isMember("monk")) out["monk"] = state["monk"];
    if (state.isMember("volt")) out["volt"] = state["volt"];
    if (state.isMember("qian")) out["qian"] = state["qian"];
    if (state.isMember("ling")) out["ling"] = state["ling"];
    if (state.isMember("shen")) out["shen"] = state["shen"];
    if (state.isMember("music")) out["music"] = state["music"];
    if (state.isMember("jade")) out["jade"] = state["jade"];
    if (state.isMember("crag")) out["crag"] = state["crag"];
    if (state.isMember("ice")) out["ice"] = state["ice"];
    for (const auto& fighter : state["fighters"]) {
        Json::Value values(Json::arrayValue);
        for (const auto key : fields) values.append(fighter[key]);
        out["fightersV1"].append(std::move(values));
    }
    return out;
}
}

GameRoomResult advanceArena(const std::string& id) {
    const auto start = Clock::now();
    GameRoomResult frame;
    std::lock_guard<std::mutex> guard(roomMutex);
    const auto it = rooms.find(id);
    if (it == rooms.end()) return frame;
    auto& room = it->second;
    if (!room.match || room.phase != "playing") return frame;
    auto& match = *room.match;
    const auto locked = Clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(locked-room.turnStart).count();
    const int target = static_cast<int>(elapsed * arena::rate / 1000000);
    frame.arenaActive = true;
    // Anchor to the room epoch. Skip missed wakeups, never queue a burst.
    frame.nextArenaTick = room.turnStart + std::chrono::microseconds(
        ((target+1LL)*1000000 + arena::rate-1)/arena::rate);
    const bool peer = room.rollback() && locked < room.peerUntil[0] && locked < room.peerUntil[1];
    const int cadence = peer ? 6 : 2;
    while (match.ticks() < target && !match.over()) match.step();
    const auto simulated = Clock::now();
    // Tick even between broadcasts. A late callback must not shift the grid.
    // An expedited input starts a fresh interval, as does a route change.
    const bool edge = !peer && room.inputChanged;
    if (room.broadcastPeriod != cadence) {
        room.broadcastPeriod = cadence;
        room.nextBroadcast = room.lastFrame + cadence;
    }
    if (!match.over() && (target == room.lastFrame || (!edge && target < room.nextBroadcast)))
        return frame;
    if (edge) room.nextBroadcast = target;
    room.nextBroadcast += ((target-room.nextBroadcast)/cadence+1)*cadence;
    room.inputChanged = false;
    room.lastFrame = match.ticks();
    room.state = match.view(room.rollback());
    for (const auto& seat : room.players) frame.recipients.insert(seat.user);
    if (match.over()) {
        frame.arenaActive = false;
        ++room.revision;
        room.phase = "finished";
        room.match.reset();
        frame.update["type"] = "gameUpdate";
        frame.update["room"] = room.snapshot(room.players.front().user);
    } else {
        // Frames carry no chat history. Regular sync still returns the latest snapshot.
        frame.update["type"] = "arenaFrame";
        frame.update["roomId"] = id;
        const bool compact = room.players[0].arenaStream && room.players[1].arenaStream;
        frame.update["state"] = compact ? streamState(room.state) : room.state;
        frame.update["simUs"] = static_cast<int>(std::chrono::duration_cast<std::chrono::microseconds>(simulated-locked).count());
        frame.update["lockUs"] = static_cast<int>(std::chrono::duration_cast<std::chrono::microseconds>(locked-start).count());
        frame.update["readyUs"] = Json::Int64(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-room.turnStart).count());
        frame.update["serverMs"] =
            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count() / 1000.0;
    }
    return frame;
}
