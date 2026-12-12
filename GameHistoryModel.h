#pragma once
#include <cstdint>
#include <string>

class GameHistoryModel
{
public:
    std::string ownerUserName;
    std::string gameId;
    std::string matchId;
    std::uint64_t endedAt = 0;
    std::string playMode;
    std::string outcome;
    std::string opponent;
    std::string myRole;
    std::string rivalRole;
    std::string score;
    std::string detail;
};
