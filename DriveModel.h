#pragma once
#include <string>
#include <cstdint>
namespace drive {
struct DriveModel {
    std::string id, owner, parent, name, object, digest;
    std::int64_t bytes;
    std::string state;
    bool star;
    std::string request;
    std::int64_t created, touched;
};
struct DriveShareModel {
    std::string token, entry, sender, scope, target;
    bool copy;
    std::int64_t expires, created;
};
}
