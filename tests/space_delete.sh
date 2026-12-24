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
db "$schema" < sql/user_space.sql
db "$schema" < sql/moment_notification.sql
db "$schema" <<'SQL'
CREATE TABLE userinfo(userName VARCHAR(50) PRIMARY KEY,nickName VARCHAR(50),avatar VARCHAR(60));
INSERT INTO userinfo VALUES ('owner','A',''),('guest','B',''),('other','C','');
CREATE TABLE friendrelation(fromUserId VARCHAR(50),toUserId VARCHAR(50),status INT);
CREATE TABLE moment(momentId BIGINT PRIMARY KEY,authorUserName VARCHAR(50),content TEXT,visibility INT DEFAULT 0,
 locationName VARCHAR(20),latitude DOUBLE,longitude DOUBLE,likeCount INT DEFAULT 0,commentCount INT DEFAULT 0,
 clientRequestId VARCHAR(80),status INT DEFAULT 0,createdAt BIGINT DEFAULT 1,updatedAt BIGINT DEFAULT 1,deletedAt BIGINT);
INSERT INTO moment(momentId,authorUserName,content) VALUES (1,'owner','a'),(2,'other','b');
CREATE TABLE momentLike(momentId BIGINT,userName VARCHAR(50));
CREATE TABLE momentComment(commentId BIGINT AUTO_INCREMENT PRIMARY KEY,momentId BIGINT,userName VARCHAR(50),
 content TEXT,replyToCommentId BIGINT,replyToUserName VARCHAR(50),status INT,createdAt BIGINT,updatedAt BIGINT,deletedAt BIGINT);
CREATE TABLE momentMedia(mediaId BIGINT,momentId BIGINT,mediaType INT,mediaUrl TEXT,thumbnailUrl TEXT,
 width INT,height INT,fileSize BIGINT,fileHash TEXT,sortOrder INT,createdAt BIGINT);
SQL
cp MomentDao.* Moment*Model.h MomentNotificationDao.* UserSpaceDao.* UserSpaceModel.h SpaceGuestbookMessageModel.h "$tmp"
echo 'struct FriendRelationDao { bool hasAcceptedRelation(const std::string&,const std::string&){return false;} };' > "$tmp/FriendRelationDao.h"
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
cat > "$tmp/test.cpp" <<'CPP'
#include "MomentDao.h"
#include "MomentNotificationDao.h"
#include "UserSpaceDao.h"
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/statement.h>
#include <cassert>
#include <thread>

int main() {
    MomentDao dao;
    MomentNotificationDao inbox;
    MomentNotificationModel n;
    dao.addComment(1,"guest","same",100,n);
    dao.addComment(1,"guest","same",101,n);
    dao.addComment(1,"owner","own",102,n);
    inbox.create("owner","guest",1,1,"",100);
    auto current=[&]{return dao.getOwnMoments("owner",0,10).at(0);};
    assert(current().getCommentCount()==3 && inbox.unreadCount("owner")==3);
    auto remove=[&](const std::string& user,int id){
        MomentNotificationModel event;
        return dao.deleteComment(1,id,user,120,event);
    };
    assert(!remove("other",1) && !remove("Guest",1) && !remove("guest",3));
    assert(!dao.deleteComment(2,1,"other",120,n));
    auto con=DatabaseConnectionPool::instance().acquire();
    std::unique_ptr<sql::Statement> st(con->createStatement());
    st->execute("CREATE TRIGGER block_count BEFORE UPDATE ON moment FOR EACH ROW SIGNAL SQLSTATE '45000'");
    try { remove("owner",1); assert(false); } catch(const sql::SQLException&) {}
    st->execute("DROP TRIGGER block_count");
    assert(current().getCommentCount()==3 && inbox.unreadCount("owner")==3);
    assert(remove("guest",1) && remove("guest",1));
    assert(current().getCommentCount()==2 && current().getComments().at(0).getCommentId()==2);
    assert(inbox.unreadCount("owner")==2 && inbox.list("owner",0,20).at(1).getCreatedAt()==101);
    assert(remove("owner",2) && remove("owner",3));
    dao.addComment(1,"guest","concurrent",130,n);
    std::thread a([&]{assert(remove("guest",4));}), b([&]{assert(remove("owner",4));});
    a.join(); b.join();
    assert(current().getComments().empty() && current().getCommentCount()==0);
    assert(inbox.unreadCount("owner")==1 && inbox.list("owner",0,5).at(0).getInteractionType()==1);

    UserSpaceDao space;
    space.addMessage("owner","guest","old",200);
    space.addMessage("owner","other","new",202);
    assert(space.listMessages("owner",1).at(0).getMessageId()==2);
    assert(space.listMessages("owner",1,2).at(0).getMessageId()==1);
    assert(!space.deleteMessage(1,"Guest",210) && !space.deleteMessage(1,"other",210));
    assert(space.deleteMessage(1,"guest",210) && space.deleteMessage(2,"owner",210));
    assert(space.deleteMessage(1,"owner",211) && !space.deleteMessage(1,"other",211));
    assert(space.listMessages("owner",10).empty());
}
CPP
${CXX:-c++} -std=c++17 -pthread -I"$JDBC_PREFIX/include" -L"$JDBC_PREFIX/lib64" -L"$JDBC_PREFIX/lib" \
 "$tmp/MomentDao.cpp" "$tmp/MomentNotificationDao.cpp" "$tmp/UserSpaceDao.cpp" "$tmp/test.cpp" \
 -lmysqlcppconn -o "$tmp/check"
TEST_SCHEMA="$schema" "$tmp/check"
echo "space deletion: OK"
