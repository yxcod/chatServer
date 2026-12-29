#pragma once
#include <string>
#include <array>
#include <cstdint>
#include <vector>
namespace points {
struct HunterPlayerModel {
    std::string owner, talents = "000000000";
    int rev=0, level=1, gold=0, xp=0, chips=0, hero=0, route=0, stage=1, cleared=0;
    std::vector<int> progress{0,0,0};
    int wins=0, runs=0, high=0;
    std::int64_t started=0, played=0;
};
struct HunterOrderModel {
    std::string owner, entry;
    int sku=0;
};
struct HunterRank {
    std::string name;
    int hero=0, level=0, cleared=0, high=0, wins=0;
    bool self=false;
    std::int64_t played=0;
};
struct HunterSeasonModel {std::string owner,payload; int banned=0;};
struct HunterRunModel {
    std::string ticket,owner;
    int stage,tier,mode,score,kills,seconds,progress,day;
    std::int64_t created;
};
struct HunterMailModel {int id;std::string recipient,title;int gold;std::string actor;std::int64_t created;std::string key;};
struct HunterClaimModel {std::string owner;int mail;};
struct HunterSessionModel {std::string owner,fingerprint;std::uint64_t version;std::int64_t expires;};
struct HunterCommand {
    std::string ticket;
    int tier=0,mode=0;
    std::string action;
    int release=-1,client=0;
    int rev=0, value=0, seconds=0, kills=0, progress=0, elites=0;
    std::array<int,6> drops{};
};
struct GameProduct {int sku,price; std::string name; bool active;};
struct HunterResult {
    std::vector<GameProduct> products;
    HunterPlayerModel player;
    HunterSeasonModel season;
    std::vector<HunterOrderModel> orders;
    std::vector<HunterRank> ranks;
    int earnedGold=0, earnedXp=0, earnedChips=0, score=0;
};
inline constexpr int hunterPrices[]={0,288,388,98};
inline constexpr const char* hunterItems[]={"",u8"流光",u8"铁壁",u8"星环尾迹"};
}
