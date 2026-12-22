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
CREATE TABLE login(id BIGINT UNSIGNED PRIMARY KEY,userAccount VARCHAR(50) UNIQUE,isBan INT,sessionVersion BIGINT UNSIGNED);
CREATE TABLE userinfo(userId BIGINT UNSIGNED PRIMARY KEY,userName VARCHAR(50) UNIQUE,nickName VARCHAR(64),region VARCHAR(64),signature VARCHAR(100),createTime BIGINT UNSIGNED);
CREATE TABLE friendrelation(status INT,fromUserId VARCHAR(50),toUserId VARCHAR(50));
CREATE TABLE groupMember(isQuit INT,userId VARCHAR(50));
INSERT INTO login VALUES(1,'fixture',0,5),(2,'closed',2,7);
INSERT INTO userinfo VALUES(9,'fixture','Example','region','signature',1700000000000);
SQL
db "$schema" < sql/admin_phase1.sql
db "$schema" < sql/admin_phase1.sql
cp AdminDao.cpp AdminDao.h AdminModel.h "$tmp"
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
cat >"$tmp/test.cpp" <<'CPP'
#include "AdminDao.h"
#include <cassert>
using namespace consoleapp;
int main(){
    const Millis now=1700000000000;
    auto a=[](){ return AdminDao::users("",-1,0,"1",nullptr).rows.at(0); };
    assert(a().state==0 && a().userId=="9");
    assert(AdminDao::users("Example",0,0,"",nullptr).total==1);
    assert(AdminDao::users("'",-1,0,"",nullptr).total==0);
    AdminDao::flush({{"fixture",now},{"closed",now}}, {now,1});
    AdminDao::flush({{"fixture",now+10}}, {now,2});
    auto s=AdminDao::overview(midnight(now),now+30);
    assert(s.active==2 && s.recent==2 && s.history.at(0).online==2);
    assert(s.total==2 && s.registrations.back()==1 && s.deleted==1);
    AdminEventModel ban{"","ban","test","","test",now,now+60000};
    AdminEventModel release{"","unban","test","","test",now};
    assert(AdminDao::change("2","7",release).empty());
    assert(AdminDao::change("1","5",ban)=="fixture");
    assert(a().state==1 && a().version=="6");
    assert(AdminDao::change("1","5",release).empty());
    AdminDao::expire(now+59999);
    assert(a().state==1);
    AdminDao::expire(now+60000);
    assert(a().state==0 && a().version=="7");
    ban.expires=0;
    assert(!AdminDao::change("1","7",ban).empty());
    AdminDao::expire(now+day);
    assert(a().state==1);
    assert(!AdminDao::change("1","8",release).empty());
    assert(!AdminDao::change("1","9",{"","kick","test","","test",now}).empty());
    assert(a().version=="10" && a().state==0);
    assert(AdminDao::events("penalty","fixture",0).total==5);
    // Reject a duplicate OTP counter and roll back the surrounding change.
    ban.otpStep=1234;
    AdminDao::event({"","signin","test","","",now,0,0,1234});
    bool rejected=false;
    try { AdminDao::change("1","10",ban); } catch(...) {rejected=true;}
    assert(rejected && a().version=="10" && a().state==0 && a().ban.reason.empty());
}
CPP
${CXX:-c++} -std=c++17 -I"$JDBC_PREFIX/include" -L"$JDBC_PREFIX/lib64" -L"$JDBC_PREFIX/lib" \
  "$tmp/AdminDao.cpp" "$tmp/test.cpp" -lmysqlcppconn -o "$tmp/check"
TEST_SCHEMA="$schema" "$tmp/check"
