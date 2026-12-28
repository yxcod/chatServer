#pragma once
#include "PointsModel.h"
namespace points {
class PointsDao {
public:
    static Result execute(const Command& command);
    static std::vector<string> expire(bool* full = nullptr);
};
}
