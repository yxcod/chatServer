#!/bin/sh
# Requires a disposable local MySQL 8 socket with passwordless test root.
# This binary never links the production connection pool or application config.
set -eu
cd "$(dirname "$0")/.."
: "${TEST_MYSQL_SOCKET:?local test socket required}" "${JDBC_PREFIX:?Connector C++ installation required}"
test -S "$TEST_MYSQL_SOCKET"
tmp=$(mktemp -d)
schema="bigchat_test_$$_$(date +%s)"
db() { mysql --no-defaults --protocol=socket --socket="$TEST_MYSQL_SOCKET" -uroot "$@"; }
db -e "CREATE DATABASE $schema CHARACTER SET utf8mb4"
trap 'db -e "DROP DATABASE $schema"; rm -rf "$tmp"' EXIT
db "$schema" <<'SQL'
CREATE TABLE login(id BIGINT UNSIGNED PRIMARY KEY,userAccount VARCHAR(50) UNIQUE,isBan INT);
CREATE TABLE userinfo(userName VARCHAR(50) UNIQUE,nickName VARCHAR(64));
CREATE TABLE friendrelation(status INT,fromUserId VARCHAR(50),toUserId VARCHAR(50));
CREATE TABLE userBlock(blockerUserName VARCHAR(50),blockedUserName VARCHAR(50));
CREATE TABLE groupMember(groupId INT,userId VARCHAR(50),isQuit INT,isMuted INT,joinTime BIGINT,PRIMARY KEY(groupId,userId));
CREATE TABLE groupChat(groupId INT PRIMARY KEY,isActive INT);
CREATE TABLE chatrecord(id BIGINT AUTO_INCREMENT PRIMARY KEY,msgId BIGINT,sendUserId TEXT,receiveType INT,
 receiveId TEXT,msgType INT,msgContent TEXT,msgStatus INT,sendTime BIGINT,readTime BIGINT,extendInfo JSON,sessionId TEXT);
CREATE TABLE conversations(convId VARCHAR(120) PRIMARY KEY,convType INT,user1Id TEXT,user2Id TEXT,groupId TEXT,lastMsg TEXT,
 lastMsgId TEXT,lastSenderId TEXT,user1UnreadCount INT,user2UnreadCount INT,updateTime BIGINT,user2isValid INT,user1isVaild INT);
CREATE TABLE groupMessage(msgId BIGINT AUTO_INCREMENT PRIMARY KEY,groupId INT,senderId TEXT,msgType INT,msgContent TEXT,
 extendInfo JSON,fileSize INT,sendTime BIGINT,isDeleted INT,isRead INT);
CREATE TABLE groupMsgRead(msgId BIGINT,userId TEXT,readTime BIGINT);
CREATE TABLE groupConversations(groupId INT PRIMARY KEY,updateTime BIGINT,lastSenderId TEXT,lastMsg TEXT,validList TEXT,msgType INT);
INSERT INTO login WITH RECURSIVE t(n) AS (SELECT 1 UNION ALL SELECT n+1 FROM t WHERE n<15) SELECT n,CONCAT('user',n),0 FROM t;
INSERT INTO friendrelation VALUES (1,'user2','user1');
INSERT INTO groupChat VALUES(1,1);
INSERT INTO groupMember SELECT 1,userAccount,0,0,1 FROM login WHERE id<>15;
SQL
db "$schema" -e "ALTER TABLE login ADD password VARCHAR(60), ADD salt VARCHAR(60); ALTER TABLE groupChat ADD creatorId VARCHAR(50), ADD groupName VARCHAR(60);"
db "$schema" < sql/admin_phase1.sql
db "$schema" < sql/drive.sql
db "$schema" < sql/drive_lock.sql
db "$schema" < sql/drive_security.sql
db "$schema" < sql/points.sql
db "$schema" < sql/points.sql
db "$schema" < sql/system_notice.sql
db "$schema" < sql/system_notice.sql
db "$schema" -e "ALTER TABLE groupMember ADD quitTime BIGINT"
db "$schema" < sql/star_shop.sql
db "$schema" < sql/star_shop.sql
cp GroupMemberDao.* GroupMemberModel.h SystemNotice* AccountDeletionDao.* PointsDao.* PointPosting.inl PointsService.* PointsModel.h HunterModel.h HunterDao.inl HunterSeason.inl HunterService.inl SqlAccess.inl GameRelease.inl GameOpsModel.h GamePacks.h GameTrust.h ThemePackStore.h EffectPackStore.h EncryptUtil.h AccessPolicy.h "$tmp"
cat > "$tmp/DatabaseConnectionPool.h" <<'CPP'
#pragma once
#include <jdbc/mysql_driver.h>
#include <jdbc/cppconn/connection.h>
#include <memory>
#include <cstdlib>
struct DatabaseConnectionPool {
    static DatabaseConnectionPool& instance(){ static DatabaseConnectionPool pool; return pool; }
    auto acquire(){
        auto driver=sql::mysql::get_mysql_driver_instance();
        std::unique_ptr<sql::Connection> c(driver->connect(
          std::string("unix://")+std::getenv("TEST_MYSQL_SOCKET"),"root",""));
        c->setSchema(std::getenv("TEST_SCHEMA"));
        return c;
    }
};
CPP
cat >"$tmp/Logger.h" <<'CPP'
#include <iostream>
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
struct Logger {
    auto createConnection(){return DatabaseConnectionPool::instance().acquire();}
    static Logger& GetInstance() { static Logger logger; return logger; }
    void error(const std::string& e){ std::cerr<<e<<std::endl; }
};
CPP
cat >"$tmp/ChatManageController.h" <<'CPP'
#include <iostream>
#define LOG_WARN std::cerr
struct ChatWSServer {static void notifySystemNotices(const std::vector<std::string>&){} static void publishPoints(const std::vector<std::string>&,Json::Value){}};
CPP
cat >"$tmp/test.cpp" <<'CPP'
#include "PointsService.h"
#include "SystemNoticeService.h"
#include "GroupMemberDao.h"
#include "AccountDeletionDao.h"
#include "PointsDao.h"
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/statement.h>
#include <jdbc/cppconn/exception.h>
#include <thread>
#include <cassert>
#include <iostream>
#include <atomic>
using namespace points;
using J=Json::Value;
J call(string name,J q){
    if ((q["op"]=="buyStyle" || q["op"]=="wearStyle") && !q.isMember("account")) q["account"]=name;
    try {return PointsService::handle(q,name,name.empty()?"operator":"");}
    catch (int code){ J r;r["code"]=code;return r;}
    catch (const sql::SQLException& e){std::cerr<<e.what()<<"\n"; throw;}
}
void sqlRun(string s){
    auto db=DatabaseConnectionPool::instance().acquire();
    std::unique_ptr<sql::Statement> st(db->createStatement()); st->execute(s);
}
int main(){
    J grant;
    grant["id"]="1"; grant["amount"]=1000; grant["note"]="奖励"; grant["op"]="grant";
    grant["key"]="0123456789abcdef";
    assert(call("user1",grant)["code"]==400);
    assert(call("",grant)["code"]==100);
    assert(call("",grant)["code"]==100);
    grant["amount"]=10; assert(call("",grant)["code"]==409);
    grant["op"]="deduct";grant["key"]="0123456789abcdee";
    assert(call("",grant)["code"]==100);
    J list;list["op"]="list";
    assert(call("user1",list)["balance"].asInt()==990);
    J send;send["op"]="send";send["mode"]="direct";send["target"]="user2";send["shares"]=1;
    send["key"]="1111111111111111";send["amount"]=1.5;assert(call("user1",send)["code"]==400);
    send["amount"]=991;assert(call("user1",send)["code"]==422);
    send["amount"]=88;assert(call("user3",send)["code"]==403);
    sqlRun("INSERT INTO userBlock VALUES('user2','user1')");
    assert(call("user1",send)["code"]==403);
    sqlRun("DELETE FROM userBlock");
    assert(AccountDeletionDao().deleteAccount("user1",1)==AccountDeletionResult::HasPoints);
    // Fail AFTER the debit. No chat or points rows may survive a failed insert.
    sqlRun("CREATE TRIGGER refuse_message BEFORE INSERT ON chatrecord FOR EACH ROW SIGNAL SQLSTATE '45000'");
    try { PointsService::handle(send,"user1");assert(false); } catch(const sql::SQLException&) {}
    sqlRun("DROP TRIGGER refuse_message");
    assert(call("user1",list)["balance"].asInt()==990);
    assert(call("user2",list)["pending"].asInt()==0);
    J first=call("user1",send); assert(first["code"]==100);
    assert(first["message"]["msgContent"].asString()==u8"[积分赠礼] #"+first["gift"].asString()+" 88");
    assert(call("user1",send)["gift"]==first["gift"]);
    assert(call("user2",list)["pending"].asInt()==88);
    J pending=list;pending["filter"]="pending";
    assert(call("user2",pending)["rows"][0]["gift"]==first["gift"]);
    J outgoing=list;outgoing["filter"]="out";outgoing["id"]="1";
    assert(call("",outgoing)["rows"].size()==2);
    outgoing["before"]=call("",outgoing)["rows"][0]["id"];
    assert(call("",outgoing)["rows"].size()==1);
    J get;get["op"]="claim";get["gift"]=first["gift"];
    assert(call("user3",get)["code"]==403);
    assert(call("user2",get)["mine"]==88);assert(call("user2",get)["mine"]==88);
    assert(call("user2",list)["balance"].asInt()==88);
    send["key"]="2222222222222222";get["gift"]=call("user1",send)["gift"];
    get["op"]="return";assert(call("user2",get)["state"]=="returned");
    get["op"]="claim";assert(call("user2",get)["mine"]==0);
    send["target"]="1";send["mode"]="equal";send["shares"]=5;send["amount"]=101;
    send["key"]="3333333333333333";assert(call("user1",send)["code"]==400);
    send["mode"]="random";
    sqlRun("UPDATE groupMember SET isMuted=1 WHERE userId='user1'");
    assert(call("user1",send)["code"]==403);
    sqlRun("UPDATE groupMember SET isMuted=0 WHERE userId='user1'");
    get["gift"]=call("user1",send)["gift"];
    assert(call("user15",get)["code"]==403);assert(call("user1",get)["code"]==403);
    std::vector<std::thread> threads;
    std::atomic<int> claimed{0},sum{0};
    for(int i=2;i<=14;++i) threads.emplace_back([&,i]{
        auto r=call("user"+std::to_string(i),get);assert(r["code"]==100);
        int n=r["mine"].asInt(); if(n){++claimed;sum+=n;}
    });
    for(auto& t:threads)t.join();assert(claimed==5 && sum==101);
    send["mode"]="equal";send["amount"]=100;send["key"]="4444444444444444";
    get["gift"]=call("user1",send)["gift"];assert(call("user2",get)["mine"]==20);
    sqlRun("UPDATE point_gift SET expires_ms=1 WHERE state='open'");
    PointsDao::expire();PointsDao::expire();
    assert(call("user3",get)["state"]=="expired");
    J info=get;info["op"]="detail";
    auto receipts=call("user1",info)["receipts"];
    assert(receipts.size()==2 && receipts[0]["amount"]==80 && receipts[1]["amount"]==20);
    assert(call("user2",info)["receipts"].empty());
    assert(call("user1",list)["balance"].asInt()==781);
    J balance;balance["op"]="balance";
    assert(call("user1",balance)["balance"].asInt()==781);
    auto notice=[](const string& actor, string op, int cursor=0){
        J q; q["op"]=op; q["owner"]="user1"; // client-supplied owner is ignored
        if(cursor)q[op=="read"?"through":"before"]=cursor;
        return notices::SystemNoticeService::handle(q,actor);
    };
    auto notifications=notice("user1","list");
    assert(notifications["latest"]==6 && notifications["read"]==0);
    const auto& rows=notifications["rows"];
    assert(rows[0]["kind"]=="bag_expired" && rows[0]["amount"]==80);
    assert(rows[1]["kind"]=="bag_completed" && rows[2]["kind"]=="gift_returned");
    assert(rows[3]["kind"]=="gift_claimed" && rows[4]["kind"]=="official_deduct");
    assert(rows[5]["kind"]=="official_grant" && rows[5]["label"]=="奖励");
    assert(notice("user1","list",3)["rows"].size()==2);
    assert(notice("user1","read",5)["read"]==5);
    assert(notice("user1","read",3)["read"]==5);
    assert(notice("user1","read",99)["read"]==5);
    assert(notice("user2","summary")["latest"]==0);
    J gift=send; gift["key"]="5555555555555555"; gift["mode"]="direct";
    gift["target"]="user2";gift["shares"]=1;gift["amount"]=15;
    assert(call("user1",gift)["code"]==100);
    sqlRun("UPDATE point_gift SET expires_ms=1 WHERE state='open'");
    assert(PointsDao::expire().size()==2);assert(PointsDao::expire().empty());
    assert(notice("user1","summary")["rows"][0]["kind"]=="gift_expired");
    assert(notice("user2","summary")["rows"][0]["kind"]=="gift_missed");
    assert(notice("user1","read",6)["latest"]==7);
    // Test the production membership update, rollback and voluntary leave.
    GroupMemberDao members;
    sqlRun("CREATE TRIGGER reject_notice BEFORE INSERT ON system_notice FOR EACH ROW SIGNAL SQLSTATE '45000'");
    grant["key"]="0011223344556677";
    try { PointsService::handle(grant,"","operator");assert(false); } catch(const sql::SQLException&) {}
    assert(call("user1",balance)["balance"].asInt()==781);
    assert(notice("user1","summary")["latest"]==7);
    assert(!members.markQuit(1,"user3",123,true,"Group"));
    assert(members.isUserInGroup(1,"user3"));
    sqlRun("DROP TRIGGER reject_notice");
    assert(members.markQuit(1,"user3",124,true,"Group"));
    assert(!members.markQuit(1,"user3",125,true,"Group"));
    auto removed=notice("user3","list");
    assert(removed["latest"]==1 && removed["rows"][0]["label"]=="Group");
    assert(removed["rows"][0]["kind"]=="group_removed");
    assert(members.markQuit(1,"user4",125,false,"Group"));
    assert(notice("user4","list")["latest"]==0);
    grant["id"]="4"; grant["op"]="grant";
    for(int i=0;i<23;++i){
        grant["key"]="abcdefabcdefab"+std::to_string(10+i);
        assert(call("",grant)["code"]==100);
    }
    auto recent=notice("user4","list");
    assert(recent["rows"].size()==20 && recent["rows"][19]["seq"]==4);
    assert(notice("user4","list",4)["rows"].size()==3);
    assert(notice("user4","read",23)["read"]==23);
    assert(notice("user1","summary")["read"]==6);
    sqlRun("DELETE FROM system_notice_state WHERE owner_id = (SELECT id FROM login WHERE userAccount = 'user4')");
    assert(notice("user4","list")["latest"]==0);
    // Concurrent distinct attempts cannot overdraw.
    send["amount"]=600;
    std::atomic<int> ok{0};
    auto spend=[&](char key){auto q=send;q["key"]=string(16,key);auto r=call("user1",q);
        if(r["code"]==100)++ok;else assert(r["code"]==422);};
    std::thread a(spend,'a'),b(spend,'b');a.join();b.join();assert(ok==1);
    // Independent wallets, one ledger. No production endpoints or accounts.
    sqlRun("INSERT INTO login(id,userAccount,isBan) VALUES(25,'buyer5',0),(16,'buyer6',0),(17,'buyer7',0),(18,'buyer8',0)");
    sqlRun("INSERT INTO groupMember(groupId,userId,isQuit,isMuted,joinTime) VALUES(1,'buyer5',0,0,1),(1,'buyer6',0,0,1)");
    auto fund=[&](string id,int amount){
        grant["id"]=id;grant["amount"]=amount;grant["key"]=string(32,'f');
        assert(call("",grant)["code"]==100);
    };
    fund("25",688); fund("16",588); fund("17",588); fund("18",588);
    J shop;shop["op"]="shop";
    J buy;buy["op"]="buyStyle";buy["suite"]=2;buy["part"]=3;buy["catalog"]=1;
    buy["key"]=string(32,'a');buy["amount"]=128;
    assert(call("",buy)["code"]==400);
    auto bad=buy;
    bad["account"]="buyer6";assert(call("buyer5",bad)["code"]==400);bad=buy;
    bad["amount"]=1;assert(call("buyer5",bad)["code"]==409);
    bad["part"]=1.0;assert(call("buyer5",bad)["code"]==400);
    bad["part"]=6;assert(call("buyer5",bad)["code"]==400);
    assert(call("user15",buy)["code"]==422);
    sqlRun("CREATE TRIGGER refuse_order BEFORE INSERT ON star_order FOR EACH ROW SIGNAL SQLSTATE '45000'");
    try { auto failed=buy; failed["account"]="buyer5"; PointsService::handle(failed,"buyer5");assert(false); } catch(const sql::SQLException&) {}
    sqlRun("DROP TRIGGER refuse_order");
    assert(call("buyer5",shop)["balance"]==688 && call("buyer5",shop)["orders"].empty());
    auto concurrent=[&](string user,J left,J right){
        J x,y;
        std::thread t([&]{x=call(user,left);}),u([&]{y=call(user,right);});
        t.join();u.join();
        return std::make_pair(x,y);
    };
    auto same=concurrent("buyer5",buy,buy);
    assert(same.first["code"]==100 && same.second["code"]==100 &&
           same.first["receipt"]==same.second["receipt"] && same.second["balance"]==560);
    auto pack=buy;pack["part"]=0;pack["amount"]=560;
    assert(call("buyer5",pack)["code"]==409); // same key, different order
    pack["key"]=string(32,'b'); pack["amount"]=688;
    assert(call("buyer5",pack)["code"]==409);
    pack["amount"]=560;
    assert(call("buyer5",pack)["unlocked"][1]==31);
    assert(call("buyer5",buy)["balance"]==0); // replay after later purchase
    assert(call("buyer5",list)["rows"][0]["kind"]=="shop");
    J wear;wear["op"]="wearStyle";wear["revision"]=0;
    for(int k=0;k<5;++k) wear["styles"].append(2);
    assert(call("buyer6",wear)["code"]==403);
    assert(call("buyer5",wear)["revision"]==1);
    wear["styles"][0]=0;assert(call("buyer5",wear)["code"]==409);
    J peers;peers["op"]="peerStyles";peers["group"]="1";
    assert(call("buyer6",peers)["rows"][0]["frame"]==2);
    assert(call("user15",peers)["rows"].empty());
    sqlRun("INSERT INTO friendrelation VALUES (1,'buyer5','buyer6')");
    J friendPeers;friendPeers["op"]="peerStyles";friendPeers["scope"]="friends";
    auto fpRows=call("buyer6",friendPeers)["rows"];
    assert(fpRows.size()==1 && fpRows[0]["account"]=="buyer5" && fpRows[0]["frame"]==2);
    assert(call("user15",friendPeers)["rows"].empty());
    pack["suite"]=1;pack["amount"]=588;
    auto another=pack;another["key"]=string(32,'c');
    auto multi=concurrent("buyer6",pack,another);
    assert(multi.first["code"].asInt()+multi.second["code"].asInt()==509);
    assert(call("buyer6",shop)["orders"].size()==1);
    auto piece=buy;piece["suite"]=1;
    concurrent("buyer7",piece,pack);
    const auto state=call("buyer7",shop);
    assert(state["orders"].size()==1);
    if(state["balance"]==460) {
        pack["amount"]=460;assert(call("buyer7",pack)["balance"]==0);
    } else assert(state["balance"]==0);
    // Last single hits cap, remaining item unlocks without another debit.
    int amounts[]={218,168,128,74};
    for(int k=0;k<4;++k) {
        piece["part"]=k+1;piece["amount"]=amounts[k];piece["key"]=string(32,'a'+k);
        assert(call("buyer8",piece)["code"]==100);
    }
    assert(call("buyer8",shop)["unlocked"][0]==31);
    assert(call("buyer8",balance)["balance"]==0);
    // A purchase and an admin deduction compete for the same last 128.
    sqlRun("INSERT INTO login(id,userAccount,isBan) VALUES(26,'buyer9',0)");
    fund("26",128);
    auto deduction=grant;
    deduction["op"]="deduct"; deduction["key"]=string(32,'d');
    auto stale=buy;stale["catalog"]=2;
    assert(call("buyer9",stale)["code"]==409);
    J paid,adjusted;
    std::thread purchase([&]{paid=call("buyer9",buy);});
    std::thread admin([&]{adjusted=call("",deduction);});
    purchase.join();admin.join();
    assert((paid["code"]==100 && adjusted["code"]==422) ||
           (paid["code"]==422 && adjusted["code"]==100));
    auto finalShop=call("buyer9",shop);
    assert(finalShop["balance"]==0);
    assert(finalShop["orders"].size()==(paid["code"]==100?1:0));
    assert(call("buyer9",list)["rows"].size()==2);
}
CPP
${CXX:-c++} -std=c++17 -pthread -I"$JDBC_PREFIX/include" -L"$JDBC_PREFIX/lib64" -L"$JDBC_PREFIX/lib" \
 -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/GroupMemberDao.cpp" "$tmp/SystemNoticeDao.cpp" "$tmp/SystemNoticeService.cpp" \
 "$tmp/AccountDeletionDao.cpp" "$tmp/PointsDao.cpp" "$tmp/PointsService.cpp" "$tmp/test.cpp" \
 -I/opt/homebrew/opt/openssl@3/include -L/opt/homebrew/opt/openssl@3/lib -lmysqlcppconn -ljsoncpp -lcrypto -o "$tmp/check"
TEST_SCHEMA="$schema" "$tmp/check"
# Net 990 for user1 and 23 grants of 10 for user4.
test "$(db "$schema" -N -e 'SELECT SUM(balance)+(SELECT SUM(remaining) FROM point_gift) FROM point_wallet')" = 1220
test "$(db "$schema" -N -e 'SELECT COUNT(*) FROM point_wallet w WHERE balance<>(SELECT SUM(delta) FROM point_entry WHERE owner_id=w.owner_id)')" = 0
test "$(db "$schema" -N -e 'SELECT COUNT(*) FROM chatrecord')" = 3
test "$(db "$schema" -N -e 'SELECT COUNT(*) FROM groupMessage')" = 3
test "$(db "$schema" -N -e 'SELECT COUNT(*) FROM admin_event')" = "$(db "$schema" -N -e "SELECT 30+COUNT(*) FROM point_entry WHERE owner_id=26 AND kind='deduct' AND request_key LIKE 'admin:%'")"
test "$(db "$schema" -N < sql/points_check.sql)" = 0
test -z "$(db "$schema" -N < sql/star_shop_check.sql)"
echo 'points + shop: OK'
