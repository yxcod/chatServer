#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <json/json.h>

namespace livegames {
using std::string;
using Json::Value;
Value handle(const Value& q,const string& admin = {});
struct ChannelModel { string game; int head=0; };
struct ReleaseModel {
    string game,folder,manifest,signature,tuning="[]",actor,reason;
    int revision=0;
    std::int64_t created=0;
};
struct HunterOnlineModel {
    string owner;
    int hero=0,stage=1,cleared=0;
    string extra="[]";
    int matchRevision=0;
};
struct PlayerSummary {string nick; int level,score,wins,cleared; std::int64_t played;};
struct Report {
    ReleaseModel current;
    std::vector<ChannelModel> channels;
    std::vector<ReleaseModel> history,candidates;
    std::vector<PlayerSummary> players;
    std::vector<string> invalid;
    string chunk;
    std::int64_t users=0,runs=0,sales=0,spent=0;
};
struct Request {
    string op,game,folder,digest,actor,hash;
    int head=0,revision=0,offset=0;
    Value tuning;
};
}
