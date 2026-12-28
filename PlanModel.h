#pragma once
#include <string>
#include <cstdint>
#include <optional>
namespace plans {
struct PlanModel {
    std::string id, owner, request;
    std::int64_t version;
    std::optional<std::int64_t> next;
    std::string document;
};
struct PlanMemberModel { std::string plan, account, state; };
struct PlanShareModel { std::string token, plan, audience, target, options, frozen; };
}
