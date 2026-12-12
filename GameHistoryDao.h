#pragma once
#include "GameHistoryModel.h"
#include <vector>

class GameHistoryDao
{
public:
    static constexpr unsigned int limit = 200;
    std::vector<GameHistoryModel> sync(
        const std::string& owner, const std::string& game,
        const std::vector<GameHistoryModel>& records,
        const std::vector<std::string>& removed) const;
};
