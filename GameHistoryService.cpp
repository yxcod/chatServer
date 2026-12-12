#include "GameHistoryService.h"
#include "GameHistoryDao.h"
#include <unordered_set>

namespace
{
bool text(const Json::Value& field, std::size_t maxBytes, bool optional = false)
{
    if (!field.isString()) return false;
    const auto value = field.asString();
    return (optional || !value.empty()) && value.size() <= maxBytes &&
        value.find('\0') == std::string::npos;
}

bool matchId(const Json::Value& field)
{
    return text(field, 96) && field.asString().find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == std::string::npos;
}

bool validRecord(const Json::Value& row, const std::string& game)
{
    if (!row.isObject() || !matchId(row["id"]) || !row["at"].isUInt64() ||
        !row["at"].asUInt64() || row["at"].asUInt64() > 253402300799999ULL ||
        !text(row["mode"], 12) || !text(row["outcome"], 16) ||
        !text(row["opponent"], 255) || !text(row["mine"], 64) ||
        !text(row["rival"], 64) || !text(row["score"], 32, true) ||
        !text(row["detail"], 255, true)) return false;

    const auto mode = row["mode"].asString();
    const auto outcome = row["outcome"].asString();
    return (mode == "online" || mode == "solo" || (mode == "local" && game != "arena")) &&
        (outcome == "win" || outcome == "loss" || outcome == "draw" ||
         (outcome == "interrupted" && mode == "online"));
}

Json::Value serialize(const GameHistoryModel& item)
{
    Json::Value row(Json::objectValue);
    row["id"] = item.matchId;
    row["at"] = Json::UInt64(item.endedAt);
    row["mode"] = item.playMode;
    row["outcome"] = item.outcome;
    row["opponent"] = item.opponent;
    row["mine"] = item.myRole;
    row["rival"] = item.rivalRole;
    row["score"] = item.score;
    row["detail"] = item.detail;
    return row;
}
}

// A private backup of the player's own log, never a source for competitive rankings.
Json::Value GameHistoryService::sync(const std::string& owner, const Json::Value& request) const
{
    Json::Value response(Json::objectValue);
    response["code"] = 400;
    if (owner.empty() || !request.isObject() || !request["userName"].isString() ||
        request["userName"].asString() != owner)
    {
        response["code"] = 403;
        return response;
    }
    if (!request["game"].isString()) return response;
    const auto game = request["game"].asString();
    if (game != "arena" && game != "gomoku" && game != "xiangqi") return response;
    const auto& records = request["records"];
    const auto& removed = request["removed"];
    if (!records.isArray() || !removed.isArray() ||
        records.size() > GameHistoryDao::limit || removed.size() > GameHistoryDao::limit)
        return response;

    std::unordered_set<std::string> ids;
    std::vector<GameHistoryModel> batch;
    std::vector<std::string> deletes;
    for (const auto& id : removed)
    {
        if (!matchId(id) || !ids.insert(id.asString()).second) return response;
        deletes.push_back(id.asString());
    }
    for (const auto& row : records)
    {
        if (!validRecord(row, game) || !ids.insert(row["id"].asString()).second)
            return response;
        batch.push_back({owner, game, row["id"].asString(), row["at"].asUInt64(),
            row["mode"].asString(), row["outcome"].asString(), row["opponent"].asString(),
            row["mine"].asString(), row["rival"].asString(), row["score"].asString(),
            row["detail"].asString()});
    }
    const auto saved = GameHistoryDao().sync(owner, game, batch, deletes);
    response["code"] = 100;
    response["game"] = game;
    response["records"] = Json::arrayValue;
    for (const auto& item : saved) response["records"].append(serialize(item));
    return response;
}
