#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Exercise the actual service / JSON contract with an in-memory DAO.
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
 GameHistoryService.cpp -x c++ - -ljsoncpp -o "$tmp/test" <<'CPP'
#include "GameHistoryDao.h"
#include "GameHistoryService.h"
#include <cassert>
#include <iostream>
#include <map>

static int calls = 0;
std::vector<GameHistoryModel> GameHistoryDao::sync(const std::string& owner,
    const std::string& game, const std::vector<GameHistoryModel>& batch,
    const std::vector<std::string>& removed) const
{
    ++calls;
    static std::map<std::string, std::map<std::string, GameHistoryModel>> db;
    auto& rows = db[owner + "/" + game];
    for (const auto& id : removed) rows.erase(id);
    for (const auto& row : batch)
    {
        assert(row.ownerUserName == owner && row.gameId == game);
        rows[row.matchId] = row;
    }
    std::vector<GameHistoryModel> result;
    for (const auto& item : rows) result.push_back(item.second);
    return result;
}

int main()
{
    GameHistoryService service;
    Json::Value q, row;
    q["userName"] = "alice";
    q["game"] = "arena";
    q["records"] = q["removed"] = Json::arrayValue;
    row["id"] = "local-18929982173814-1";
    row["at"] = Json::UInt64(1789000000000ULL);
    row["mode"] = "solo";
    row["outcome"] = "win";
    row["opponent"] = "电脑 · 轻松";
    row["mine"] = "赤霄";
    row["rival"] = "凌霜";
    row["score"] = "2 : 1";
    row["detail"] = "2分05秒";
    q["records"].append(row);
    auto sync = [&](const Json::Value& body) { return service.sync("alice",body); };
    assert(service.sync("bob",q)["code"] == 403);
    for (auto game : {"mahjong","unknown"})
    {
        auto bad = q;
        bad["game"] = game;
        assert(sync(bad)["code"] == 400);
    }
    for (auto key : {"id","at","mode","outcome","mine","opponent"})
    {
        auto bad = q;
        bad["records"][0][key] = Json::nullValue;
        assert(sync(bad)["code"] == 400);
    }
    auto overlap = q;
    overlap["removed"].append(row["id"]);
    assert(sync(overlap)["code"] == 400);
    auto invalid = q;
    invalid["records"].append(row);
    assert(sync(invalid)["code"] == 400);
    invalid["records"].resize(201);
    assert(sync(invalid)["code"] == 400);
    assert(!calls);
    assert(sync(q)["code"] == 100);
    assert(sync(q)["records"].size() == 1);
    auto restore = q;
    restore["records"].clear();
    assert(sync(restore)["records"][0] == row);
    auto other = restore;
    other["userName"] = "bob";
    assert(service.sync("bob",other)["records"].empty());
    for (auto game : {"gomoku","xiangqi"})
    {
        auto board = restore;
        board["game"] = game;
        assert(sync(board)["records"].empty());
        auto item = row;
        item["mode"] = "local";
        item["score"] = "";
        board["records"].append(item);
        assert(sync(board)["records"].size() == 1);
        board["records"][0]["outcome"] = "loss";
        auto replay = sync(board);
        assert(replay["records"].size() == 1 && replay["records"][0]["outcome"] == "loss");
        board["records"].clear();
        board["removed"].append(item["id"]);
        assert(sync(board)["records"].empty());
        assert(sync(board)["records"].empty());
    }
    assert(sync(restore)["records"][0] == row);
    std::cout << "Game history contract passed\n";
}
CPP
"$tmp/test"
