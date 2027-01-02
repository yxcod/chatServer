#pragma once
#include <string>
#include <cstdint>
namespace square
{
struct ItemModel
{
    std::int64_t id;
    std::string kind, owner;
    std::int64_t parent, stamp;
    int state;
    std::string doc;
};
struct EdgeModel
{
    std::string owner, kind, target, val;
    std::int64_t stamp;
};
struct ChunkModel
{
    std::string asset;
    int part;
    std::string owner;
    std::int64_t post, stamp;
    std::string payload;
};
} // namespace square
