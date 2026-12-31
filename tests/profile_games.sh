#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
    UserSpaceService.cpp -x c++ - -ljsoncpp -o "$tmp/test" <<'CPP'
#include "UserSpaceService.h"
#include "GamePresence.h"
#include "UserSpaceDao.h"
#include "UserBlockDao.h"
#include <cassert>
#include <stdexcept>
#include <iostream>

static int writes = 0, guestbook = 0, reads = 0;
bool UserBlockDao::isBlockedEitherDirection(const std::string& viewer, const std::string&) const
{ return viewer == "blocked"; }
UserSpaceModel UserSpaceDao::getSpace(const std::string& owner) const
{
    assert(owner == "alice");
    UserSpaceModel space;
    space.setCoverImageUrl("coast.jpg");
    return space;
}
UserSpaceModel UserSpaceDao::getRecentGames(const std::string& owner, const std::string& viewer) const
{
    ++reads;
    assert(owner == "alice");
    UserSpaceModel space;
    if (viewer == "old") throw std::runtime_error("simulated pending migration");
    if (viewer == owner || viewer == "friend")
        space.setRecentGames(R"({"mahjong":87,"arena":100,"gomoku":99,"xiangqi":72,"bug_hunter":"1798690000000","other":144})");
    return space;
}
void UserSpaceDao::recordGame(const std::string& owner, const std::string& id, std::uint64_t now) const
{
    assert(owner == "alice" && (id == "mahjong" || id == "bug_hunter") && now > 0);
    ++writes;
}
std::vector<SpaceGuestbookMessageModel> UserSpaceDao::listMessages(const std::string&, unsigned int, std::uint64_t) const
{ ++guestbook; return {}; }
UserSpaceModel UserSpaceDao::updateCover(const std::string&, const std::string&, std::uint64_t) const
{ return {}; }
SpaceGuestbookMessageModel UserSpaceDao::addMessage(const std::string&, const std::string&, const std::string&, std::uint64_t) const
{ return {}; }
bool UserSpaceDao::deleteMessage(std::uint64_t, const std::string&, std::uint64_t) const { return false; }

int main()
{
    GamePresence live;
    const auto start = GamePresence::Clock::now();
    using namespace std::chrono_literals;
    assert(live.watch("friend", "alice", true, start).empty());
    assert(live.watch("stranger", "alice", false, start).empty());
    assert(live.heartbeat("alice", "arena", start) == GamePresence::Viewers{"friend"});
    assert(live.watch("friend", "alice", true, start) == "arena");
    assert(live.watch("stranger", "alice", false, start).empty());
    assert(live.heartbeat("alice", "arena", start + 15s).empty());
    assert(live.watch("friend", "alice", true, start + 31s) == "arena");
    assert(live.watch("friend", "alice", true, start + 45s).empty());
    assert(live.heartbeat("alice", "arena", start + 46s).count("friend"));
    assert(live.heartbeat("alice", "unknown", start + 47s).count("friend"));
    assert(live.watch("friend", "alice", true, start + 47s).empty());
    assert(live.heartbeat("alice", "mahjong", start + 48s).count("friend"));
    assert(live.heartbeat("alice", "", start + 49s).count("friend"));
    assert(live.heartbeat("alice", "xiangqi", start + 50s).count("friend"));
    assert(live.disconnect("alice").count("friend"));
    assert(live.watch("friend", "alice", true).empty());
    assert(live.watch("friend", "alice", false).empty());
    assert(live.heartbeat("alice", "arena").empty());
    assert(live.watch("friend", "alice", true) == "arena");
    assert(live.watch("friend", "bob", true).empty());
    assert(live.heartbeat("alice", "").empty());
    assert(live.heartbeat("bob", "gomoku", start + 100s).empty());
    UserSpaceService service;
    Json::Value q;
    q["ownerUserName"] = "alice";
    q["gameId"] = "mahjong";
    assert(service.recordGame("bob", q)["code"] == 403);
    assert(service.recordGame("alice", q)["code"] == 100);
    q["gameId"] = "bug_hunter";
    assert(service.recordGame("alice", q)["code"] == 100);
    GamePresence solo;
    bool started = false;
    solo.heartbeat("alice", "bug_hunter", start, &started);
    assert(started);
    solo.heartbeat("alice", "bug_hunter", start + 10s, &started);
    assert(!started);
    solo.heartbeat("alice", "", start + 11s, &started);
    assert(!started);
    solo.heartbeat("alice", "unknown", start + 12s, &started);
    assert(!started);
    solo.heartbeat("alice", "bug_hunter", GamePresence::Clock::now(), &started);
    assert(started);
    assert(solo.watch("friend", "alice", true) == "bug_hunter");
    q["gameId"] = "arena.other";
    assert(service.recordGame("alice", q)["code"] == 101);
    assert(writes == 2);

    q = Json::objectValue;
    q["targetUserName"] = "alice";
    q["profileOnly"] = true;
    assert(service.detail("blocked",q)["code"] == 403 && reads == 0);
    for (auto who : {"alice","friend"})
    {
        const auto data = service.detail(who,q)["data"];
        assert(data.size() == 4 && !data.isMember("messages"));
        const auto& games = data["recentGames"];
        assert(games.size() == 4 && games[0] == "bug_hunter" && games[1] == "arena" && games[2] == "gomoku"
            && games[3] == "mahjong");
    }
    for (auto who : {"stranger","old"})
    {
        const auto data = service.detail(who,q)["data"];
        assert(data["coverImageUrl"] == "coast.jpg" && data["recentGames"].empty());
    }
    assert(guestbook == 0);
    q.removeMember("profileOnly");
    const auto data = service.detail("alice",q)["data"];
    assert(guestbook == 1 && data.isMember("messages") && !data.isMember("recentGames"));
    std::cout << "profile games passed\n";
}
CPP
"$tmp/test"
