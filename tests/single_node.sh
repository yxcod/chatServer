#!/bin/sh
# Isolated component tests. No server, network or application config.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include "SingleNode.h"
#include "HeartbeatManager.h"
#include <algorithm>
#include <cassert>
#include <future>
#include <iostream>
#include <stdexcept>
using namespace std::chrono_literals;
struct Row {
    unsigned index;
    std::string getUserId() const { return std::to_string(index); }
    uint64_t getReadTime() const { return index+1; }
};
int statements, inserted, failAt;
namespace sql {
struct PreparedStatement {
    int slots, n=0;
    void setUInt64(int i, uint64_t value) {
        assert(i==++n && (i%3==1 ? value==9999 : (i%3==0 && value==inserted+i/3)));
    }
    void setString(int i, const std::string& name) {
        assert(i==++n && i%3==2 && name==std::to_string(inserted+i/3));
    }
    int executeUpdate() {
        assert(slots==n && n%3==0 && n<=128*3);
        inserted+=n/3;
        return n/3 - (++statements==failAt);
    }
};
}
struct Fake {
    sql::PreparedStatement* prepareStatement(const std::string& query) {
        return new sql::PreparedStatement{int(std::count(query.begin(),query.end(),'?'))};
    }
};
void writeRows(unsigned size, int failure=0) {
    Fake db; auto con=&db;
    unsigned serverMsgId=9999;
    std::vector<Row> readModels;
    for(unsigned i=0;i<size;++i) readModels.push_back({i});
    statements=inserted=0; failAt=failure;
CPP
sed -n '/for (size_t base = 0; base < readModels.size()/,/^        }$/p' GroupMessageDao.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
    assert(inserted==size && statements==(size+127)/128);
}
int main() {
    for(auto size:{0,1,127,128,129,256,1000}) writeRows(size);
    assert(statements==8);
    try { writeRows(300,2); assert(false); } catch (const std::runtime_error&) {assert(statements==2);}
    HeartbeatManager hb;
    auto now=HeartbeatManager::Clock::now();
    hb.connected("a",now);
    hb.connected("b",now+1s);
    assert(hb.oldestExpired(now+30s).empty());
    assert(hb.renew("a",now+20s));
    assert(hb.oldestExpired(now+32s)=="b");
    hb.disconnected("b");
    assert(!hb.renew("b",now+32s));
    auto failed=hb.takeChanges(256);
    assert(failed.size()==2 && failed.at("a") && !failed.at("b"));
    hb.connected("b",now+32s);
    hb.retry(failed);
    auto retry=hb.takeChanges(256);
    assert(retry.size()==2 && retry.at("a") && retry.at("b"));
    hb.disconnected("b"); hb.disconnected("a"); hb.takeChanges(256);
    std::vector<std::string> users;
    for(int i=0;i<30000;++i) {
        users.push_back(std::to_string(i));
        hb.connected(users.back(),now);
    }
    size_t flushed=0;
    while(auto count=hb.takeChanges(256).size()) { assert(count<=256); flushed+=count; }
    assert(flushed==users.size());
    for(int round=1;round<=10;++round)
        for(auto& user:users) assert(hb.renew(user,now+round*15s));
    assert(hb.takeChanges(256).empty());
    for(auto& user:users) {
        assert(hb.oldestExpired(now+181s)==user);
        hb.disconnected(user);
    }
    assert(hb.oldestExpired(now+181s).empty());
    single_node::PeerBudget peer;
    assert(peer.offer(peer.limit) && !peer.offer(1));
    peer.renew(); assert(peer.offer(123));
    std::promise<void> busy, unblock, other;
    std::vector<int> order;
    {
        single_node::Workers workers(2,2,10);
        auto start=unblock.get_future().share();
        assert(workers.post(0,1,[&]{busy.set_value();start.wait();}));
        busy.get_future().wait();
        assert(workers.post(0,7,[&]{order.push_back(1);throw 42;}));
        assert(!workers.post(0,4,[]{}));
        assert(workers.post(2,3,[&]{order.push_back(2);}));
        assert(!workers.post(0,0,[]{}));
        assert(workers.post(1,1,[&]{other.set_value();}));
        assert(other.get_future().wait_for(2s)==std::future_status::ready);
        assert(workers.rejected==2);
        unblock.set_value();
    }
    assert((order==std::vector<int>{1,2}));
    std::atomic<unsigned> accepted{0}, processed{0};
    {
        single_node::Workers workers(4);
        std::vector<std::thread> producers;
        for(int p=0;p<8;++p) producers.emplace_back([&] {
            for(int i=0;i<5000;++i)
                if(workers.post(i,128,[&]{++processed;})) ++accepted;
        });
        for(auto& t:producers) t.join();
        assert(accepted+workers.rejected==40000);
    }
    assert(accepted==processed);
    std::cout<<"30000 leases, 300000 renewals, 40000 offers, 1000 receipt rows in 8 statements: OK\n";
}
CPP
${CXX:-c++} -std=c++17 -O2 -pthread -I. "$tmp/check.cpp" -o "$tmp/check"
"$tmp/check"
python3 - <<'PY'
import re, sqlite3, pathlib
db = sqlite3.connect(':memory:')
db.executescript("""
CREATE TABLE friendrelation(fromUserId TEXT,toUserId TEXT,status INT,fromRemark TEXT,toRemark TEXT);
CREATE TABLE userinfo(userName TEXT,state INT,modifyTime INT);
CREATE TABLE userBlock(blockerUserName TEXT,blockedUserName TEXT);
INSERT INTO userinfo VALUES ('a',0,1),('b',0,1),('c',0,1),('d',0,1);
INSERT INTO friendrelation VALUES ('a','b',1,'private','Bob'),('c','a',1,'Cam','hidden'),('a','d',0,NULL,NULL);
""")
src = pathlib.Path('FriendRelationDao.cpp').read_text()
def query(name):
    sql = src.split('FriendRelationDao::'+name+'(',1)[1].split('selectSql =',1)[1].split(';',1)[0]
    return ''.join(re.findall(r'"([^"]*)"',sql))
listing, accepted = map(query, ['getAllFriendWithUserId','hasAcceptedRelation'])
def check(names):
    rows = list(db.execute(listing,('a','a',1,'a','a','a')))
    assert sorted(x[0] for x in rows)==names
    assert all(x[-1]=={'b':'Bob','c':'Cam'}[x[0]] for x in rows)
    for u in 'bcd':
        assert bool(db.execute(accepted,('a',u,u,'a',1,'a',u,u,'a')).fetchone()) == (u in names)
check(['b','c'])
db.execute("INSERT INTO userBlock VALUES ('b','a')")
check(['c'])
db.execute("INSERT INTO userBlock VALUES ('a','c')")
check([])
print('friendship, pending and both directions of blocking: OK')
PY
