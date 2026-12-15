#!/bin/sh
# Run the real conversation query and serializer with controlled DB results.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include <cassert>
#include <memory>
#include <stdexcept>
#include <vector>
#include <json/json.h>
#include "GroupConversationModel.h"

int rows;
namespace sql {
struct ResultSet {
    bool next() {
        if (rows < 0) throw std::runtime_error("database unavailable");
        if (!rows) return false;
        --rows;
        return true;
    }
    unsigned getUInt(const char*) { return 1; }
    uint64_t getUInt64(const char*) { return 123456; }
    std::string getString(const char*) { return "hello"; }
};
struct PreparedStatement {
    void setString(int, const std::string&) {}
    ResultSet* executeQuery() { return new ResultSet; }
};
}
struct Logger {
    static Logger& GetInstance() { static Logger logger; return logger; }
    Logger* createConnection() { return this; }
    sql::PreparedStatement* prepareStatement(const char*) { return new sql::PreparedStatement; }
    void error(const char*) {}
};
struct GroupMessageDao {
    int getUnreadCountByUserAndGroup(const std::string&, uint64_t) { return 0; }
    struct Message { std::string getExtendInfo() const { return "{}"; } };
    std::vector<Message> getRecentMessages(uint64_t, int) { return {}; }
};
struct GroupConversationDao {
    std::vector<GroupConversationModel> getConversationsByUser(const std::string&) const;
};
struct GroupService { Json::Value getGroupConversations(const Json::Value&); };
CPP
sed -n '/^std::vector<GroupConversationModel> GroupConversationDao::getConversationsByUser(/,/^}/p' GroupConversationDao.cpp >> "$tmp/check.cpp"
sed -n '/^Json::Value GroupService::getGroupConversations(/,/^}/p' GroupService.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int main() {
    Json::Value user;
    user["userName"] = "test";
    auto load = [&] { return GroupService().getGroupConversations(user); };
    rows = 0;
    const auto empty = load();
    assert(empty["code"] == 100 && empty["conversations"].isArray());
    assert(empty["conversations"].empty());
    rows = 1;
    const auto populated = load();
    assert(populated["code"] == 100 && populated["conversations"].size() == 1);
    assert(populated["conversations"][0]["groupId"].asUInt64() == 123456);
    rows = -1;
    const auto failure = load();
    assert(failure["code"] == 500 && !failure.isMember("conversations"));
}
CPP
if command -v pkg-config >/dev/null && pkg-config --exists jsoncpp; then
    set -- $(pkg-config --cflags --libs jsoncpp)
elif command -v brew >/dev/null; then
    prefix=$(brew --prefix jsoncpp)
    set -- "-I$prefix/include" "-L$prefix/lib" -ljsoncpp
else
    set -- -ljsoncpp
fi
${CXX:-c++} -std=c++17 -I. "$tmp/check.cpp" "$@" -o "$tmp/check"
"$tmp/check"
