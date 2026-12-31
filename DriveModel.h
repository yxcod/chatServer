#pragma once
#include <string>
#include <cstdint>
namespace drive {
struct DriveProductModel {
    std::int64_t sku;
    std::string title;
    std::int64_t gb, price;
    bool listed;
    std::int64_t revision, changed;
};
struct DriveOrderModel {
    std::string entry, owner;
    std::int64_t sku, revision;
    std::string title;
    std::int64_t gb, price, before, created;
};
struct DriveLockModel {
    std::string owner, salt, hash;
    std::int64_t failures;
    std::string grant;
    std::int64_t expires;
};
struct DriveMigrationModel {int id; bool enabled; std::string failedId,keyId;};
struct DrivePairModel {
    std::string owner,id,publicKey,envelope;
    std::int64_t expires;
    std::string session;
};
struct DriveVaultModel {
    std::string owner,recovery,deviceHash,proofHash;
    std::int64_t created;
};
struct DriveModel {
    std::string id, owner, parent, name, object, digest;
    std::int64_t bytes;
    std::string state;
    bool star;
    std::string request;
    std::int64_t created, touched;
    std::string box{};
    bool vault() const {return !box.empty() && box.front()=='v';}
};
struct DriveShareModel {
    std::string token, entry, sender, scope, target;
    bool copy;
    std::int64_t expires, created;
};
}
