#pragma once
#include "PointsModel.h"
namespace points {
class PointsDao {
public:
    static Result execute(const Command& command);
    static void expire();
};
}
