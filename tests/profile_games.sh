#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
    UserSpaceService.cpp -x c++ - -ljsoncpp -o "$tmp/test" <<'CPP'
#include "UserSpaceService.h"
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
        space.setRecentGames(R"({"mahjong":87,"arena":100,"gomoku":99,"xiangqi":72,"other":144})");
    return space;
}
void UserSpaceDao::recordGame(const std::string& owner, const std::string& id, std::uint64_t now) const
{
    assert(owner == "alice" && id == "mahjong" && now > 0);
    ++writes;
}
std::vector<SpaceGuestbookMessageModel> UserSpaceDao::listMessages(const std::string&, unsigned int) const
{ ++guestbook; return {}; }
UserSpaceModel UserSpaceDao::updateCover(const std::string&, const std::string&, std::uint64_t) const
{ return {}; }
SpaceGuestbookMessageModel UserSpaceDao::addMessage(const std::string&, const std::string&, const std::string&, std::uint64_t) const
{ return {}; }
bool UserSpaceDao::deleteMessage(std::uint64_t, const std::string&, std::uint64_t) const { return false; }

int main()
{
    UserSpaceService service;
    Json::Value q;
    q["ownerUserName"] = "alice";
    q["gameId"] = "mahjong";
    assert(service.recordGame("bob", q)["code"] == 403);
    assert(service.recordGame("alice", q)["code"] == 100);
    q["gameId"] = "arena.other";
    assert(service.recordGame("alice", q)["code"] == 101);
    assert(writes == 1);

    q = Json::objectValue;
    q["targetUserName"] = "alice";
    q["profileOnly"] = true;
    assert(service.detail("blocked",q)["code"] == 403 && reads == 0);
    for (auto who : {"alice","friend"})
    {
        const auto data = service.detail(who,q)["data"];
        assert(data.size() == 4 && !data.isMember("messages"));
        const auto& games = data["recentGames"];
        assert(games.size() == 4 && games[0] == "arena" && games[1] == "gomoku"
            && games[2] == "mahjong" && games[3] == "xiangqi");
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
