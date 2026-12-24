#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace notices {
struct SystemNoticeStateModel {
    std::string owner;
    std::int64_t latest = 0, read = 0;
};
struct SystemNoticeModel {
    std::string owner;
    std::int64_t seq = 0;
    std::string kind, reference, label;
    int amount = 0;
    std::int64_t created = 0;
};
struct Page {
    SystemNoticeStateModel state;
    std::vector<SystemNoticeModel> rows;
};
}
