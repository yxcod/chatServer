#!/bin/sh
# Compile both history serializers against deterministic DAO results.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include <algorithm>
#include <cassert>
#include <unordered_map>
#include <vector>
#include <json/json.h>
#include "GroupMessageModel.h"
#include "GroupMsgReadModel.h"

struct Row {
    uint64_t id;
    uint64_t getId() const { return id; }
    uint64_t getMsgId() const { return id + 100; }
    uint64_t getSendTime() const { return 1000; }
    int getMsgType() const { return 1; }
    int getMsgStatus() const { return 3; }
    std::string getSendUserId() const { return "a"; }
    std::string getReceiveId() const { return "b"; }
    std::string getSessionId() const { return "b_a"; }
};
void writePrivateBody(const Row&, Json::Value&) {}
int toClientMessageType(int value) { return value; }
struct ChatDao {
    std::vector<Row> getRecentChatRecordsBySessionId(std::string, std::string,
        int limit, uint64_t time, uint64_t id) {
        assert(!id || time == 1000);
        std::vector<Row> result;
        for (auto n = id ? id-1 : 401; n && limit-- > 0; --n) result.push_back({n});
        return result;
    }
};
struct GroupMemberDao {
    bool isUserInGroup(uint64_t, std::string user) { return user == "a"; }
};
struct GroupMessageDao {
    std::vector<GroupMessageModel> getRecentMessages(uint64_t, std::size_t limit,
        uint64_t time, uint64_t id) {
        assert(!id || time == 1000);
        std::vector<GroupMessageModel> result;
        for (auto n = id ? id-1 : 401; n && limit-- > 0; --n)
            result.emplace_back(n, 1, "a", 1, "", "", 0, 1000, 0, 0);
        std::reverse(result.begin(),result.end());
        return result;
    }
};
struct GroupMsgReadDao {
    std::vector<GroupMsgReadModel> getReadStatusesByMessages(const std::vector<uint64_t>&) { return {}; }
};
struct ChatService { Json::Value getRecentChatRecords(const Json::Value&); };
struct GroupService { Json::Value getGroupChatRecord(const Json::Value&,const std::string&); };
CPP
sed -n '/^Json::Value ChatService::getRecentChatRecords(/,/^}/p' ChatService.cpp >> "$tmp/check.cpp"
sed -n '/^Json::Value GroupService::getGroupChatRecord(/,/^}/p' GroupService.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int main() {
    Json::Value q;
    q["groupId"]=1; q["limit"]=100;
    q["userName"]="a"; q["conversationId"]="b_a";
    assert(GroupService().getGroupChatRecord(q,"other")["code"] == 403);
    for (bool group : {false,true}) {
        auto load = [&] { return group ? GroupService().getGroupChatRecord(q,"a")
                                     : ChatService().getRecentChatRecords(q); };
        const auto key = group ? "messages" : "messageList";
        assert(load()[key].size()==100 && !load().isMember("hasMore"));
        q["beforeId"]=0;
        int next=401;
        do {
            auto page=load();
            const auto& rows=page[key];
            assert(rows.size()==(next==1 ? 1 : 100));
            for (unsigned i=0;i<rows.size();++i) {
                const auto& row=rows[group ? rows.size()-1-i : i];
                assert(row["msgId"].asInt()==next--+(group ? 0 : 100));
            }
            assert(page["hasMore"].asBool()==(next>0));
            q["beforeId"]=page["beforeId"];
            q["beforeTime"]=page["beforeTime"];
        } while(next>0);
        q.removeMember("beforeId"); q.removeMember("beforeTime");
    }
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
# Run the actual keyset predicates with timestamp ties and gaps in row IDs.
python3 - <<'PY'
from pathlib import Path
import sqlite3,re
db = sqlite3.connect(':memory:')
db.execute('create table records(id integer, msgId integer, sendTime integer)')
db.executemany('insert into records values(?,?,?)', [(i*2,i*3,i//7) for i in range(1,402)])
for file,key,step in [('ChatDao.cpp','id',2), ('GroupMessageDao.cpp','msgId',3)]:
    source=Path(file).read_text()
    predicate=re.search(r'"AND (\(\? = 0 OR [^"]+\)) "',source)[1]
    sql=f'SELECT {key},sendTime FROM records r WHERE {predicate} ORDER BY sendTime DESC,{key} DESC LIMIT 101'
    seen=[]
    cursor=t=0
    for page in range(5):
        rows=db.execute(sql,(cursor,t,t,cursor)).fetchall()[:100]
        seen.extend(i for i,_ in rows)
        cursor,t=rows[-1]
    assert seen == [i*step for i in range(401,0,-1)]
PY
