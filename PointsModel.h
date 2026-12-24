#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace points {
using Number = std::int64_t;
using std::string;
struct PointWalletModel {
    string owner;
    Number balance = 0;
};
struct PointGiftModel {
    string id, sender, recipient, group, mode, state, note;
    int total = 0, remaining = 0, shares = 0, available = 0;
    Number created = 0, expires = 0, messageId = 0;
    string senderName, targetName, session, content;
    std::vector<string> audience;
};
struct PointEntryModel {
    string id, owner, kind, gift, key, note;
    int delta = 0;
    Number after = 0, created = 0;
    string state, mode, peer, groupName;
};
struct Command {
    string op, actor, admin, owner, target, mode, gift, key, note, filter, before;
    int amount = 0, shares = 1;
};
struct Result {
    PointWalletModel wallet;
    PointGiftModel gift;
    std::vector<PointEntryModel> entries;
    std::vector<string> noticeAccounts;
    Number pending = 0;
    int mine = 0;
    bool publish = false, canClaim = false;
};
}
