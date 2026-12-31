#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace media {
using Path = std::filesystem::path;
using Bytes = std::uintmax_t;
inline constexpr Bytes reserve = 10ULL * 1024 * 1024 * 1024;
extern const char fullMessage[];

struct Disk {
    std::string id, label;
    Path root;
    bool writable = true;
};
struct Event {
    std::string kind, reason;
    std::int64_t time;
};
struct Status {
    std::string active;
    Bytes available = 0;
    bool blocked = false;
    bool spoolLow = false;
    unsigned missing = 0;
};
struct Part {
    Path relative; // type / owner / name, never supplied as a path by the client
    std::string_view data;
};
enum class Outcome { saved, full, conflict, failed };
struct Result {
    Outcome outcome;
    std::vector<Path> files;
};

// The same instance serves all controller threads. Tests supply fake volumes,
// never mount drives or change the host's disk usage.
struct Upload {
    Path relative;
    std::string accountKey, digest;
    Bytes total, offset;
    enum class Action { status, append, finish, cancel } action;
    std::string_view data;
    bool video;
    std::function<bool(const Path&)> verify{};
    std::function<bool(const Path&)> retry{};
    bool sealed=false;
};
struct Receipt {
    int code;
    Bytes offset = 0;
    Path file{};
};
void discardDigest(const Path& file) noexcept;
std::string verifiedDigest(const Path& file);

class Storage {
  public:
    using Scan = std::function<std::vector<Disk>()>;
    using Space = std::function<Bytes(const Path &)>;
    using Protect = std::function<bool(const Path &)>;
    Storage(Path base, Scan scan, Space space);
    ~Storage();
    Result save(const std::vector<Part> &parts, const Protect &protect = {});
    Receipt transfer(const Upload& upload);
    void expireTransfers();
    Path find(const Path &relative);
    Path start();
    bool canReceive(Bytes size);
    Status status();
    void monitor(const std::function<void(const Event &)> &deliver);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
Storage &storage();
} // namespace media
