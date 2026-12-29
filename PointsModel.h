#pragma once
#include "HunterModel.h"
#include <string>
#include <array>
#include <map>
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
// Catalog indices are durable protocol IDs. Never reuse an index for a new item.
inline constexpr int catalogVersion = 1;
inline constexpr int maxSuiteId = 250;
inline constexpr int defaultSuiteCount = 7;
inline constexpr int defaultBundlePrices[defaultSuiteCount] = {588,688,628,728,698,658,688};
inline constexpr int piecePrices[] = {218,168,128,138,108};
inline constexpr int effectEpicBundlePrice = 498;
inline constexpr int effectFunnyBundlePrice = 288;

struct StarEffectCatalogModel {
    string effectId, title, subtitle, badgeLabel, category, configJson;
    int price = 98;
    int status = 1; // 1 = on sale, 0 = off shelf (existing owners keep sending)
    int sortOrder = 100;
    Number updatedMs = 0;
};
struct StarEffectOrderModel {
    string entryId, owner, effectId, bundleGroup, grantedIds;
    PointEntryModel entry;
};

struct StarSuiteCatalogModel {
    int suiteId = 0;
    string name, tagline, badgeLabel, wallpaperUrl, themeJson;
    int bundlePrice = 588;
    std::array<int,5> piecePrices{218,168,128,138,108};
    std::array<string,5> pieceNames{};
    int status = 1; // 1 = on sale, 0 = off shelf (existing owners keep wearing)
    int sortOrder = 100;
    Number updatedMs = 0;
};
struct StarOrderModel {
    string entryId, owner;
    int suite=0, part=0, catalog=0, granted=0;
    PointEntryModel entry;
};
struct StarOutfitModel {
    string owner;
    std::array<int,5> styles{};
    Number revision=0;
};
struct VisibleStyle {
    string account;
    int palette=0, wallpaper=0, bubble=0, frame=0, tap=0;
};
struct Command {
    HunterCommand hunter;
    int suite=0, part=0, catalog=0;
    string targetGroup, effectId;
    StarOutfitModel outfit;
    StarSuiteCatalogModel catalogEdit;
    StarEffectCatalogModel effectEdit;
    string op, actor, admin, owner, target, mode, gift, key, note, filter, before;
    int amount = 0, shares = 1;
};
struct Result {
    HunterResult hunter;
    std::vector<StarOrderModel> orders;
    std::vector<StarEffectOrderModel> effectOrders;
    std::vector<StarSuiteCatalogModel> catalogSuites;
    std::vector<StarEffectCatalogModel> catalogEffects;
    std::map<int,int> unlocked, spent;
    std::vector<string> ownedEffects;
    std::map<string,int> effectSpentByCategory;
    StarOutfitModel outfit;
    std::vector<VisibleStyle> peers;
    string receipt;
    PointWalletModel wallet;
    PointGiftModel gift;
    std::vector<PointEntryModel> entries;
    std::vector<string> noticeAccounts;
    Number pending = 0;
    int mine = 0;
    bool publish = false, canClaim = false;
};
}
