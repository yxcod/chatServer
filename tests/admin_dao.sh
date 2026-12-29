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
CREATE TABLE login(id BIGINT UNSIGNED PRIMARY KEY,userAccount VARCHAR(50) UNIQUE,isBan INT,sessionVersion BIGINT UNSIGNED,password VARCHAR(64),salt VARCHAR(32));
CREATE TABLE userinfo(userId BIGINT UNSIGNED PRIMARY KEY,userName VARCHAR(50) UNIQUE,nickName VARCHAR(64),region VARCHAR(64),signature VARCHAR(100),createTime BIGINT UNSIGNED);
CREATE TABLE friendrelation(status INT,fromUserId VARCHAR(50),toUserId VARCHAR(50));
CREATE TABLE groupMember(isQuit INT,userId VARCHAR(50));
INSERT INTO login(id,userAccount,isBan,sessionVersion) VALUES(1,'fixture',0,5),(2,'closed',2,7);
INSERT INTO userinfo VALUES(9,'fixture','Example','region','signature',1700000000000);
SQL
db "$schema" < sql/admin_phase1.sql
db "$schema" < sql/user_report.sql
db "$schema" < sql/admin_phase1.sql
db "$schema" < sql/user_report.sql
db "$schema" < sql/admin_safety.sql
db "$schema" <<'SQL'
CREATE TABLE chatrecord (id INT PRIMARY KEY);
INSERT INTO chatrecord WITH RECURSIVE x(n) AS (SELECT 1 UNION ALL SELECT n+1 FROM x WHERE n<1000) SELECT n FROM x;
CREATE TABLE groupMessage AS SELECT 1 id;
CREATE TABLE groupConversations AS SELECT 1 id;
CREATE TABLE groupMsgRead AS SELECT 1 id;
CREATE TABLE conversations AS SELECT 1 id;
CREATE TABLE private_chat_history_visibility AS SELECT 1 id;
CREATE TABLE voiceTranscription AS SELECT 1 id;
CREATE TABLE groupResource AS SELECT 1 id;
CREATE TABLE moment AS SELECT 1 id;
INSERT INTO friendrelation VALUES(1,'fixture','friend');
INSERT INTO groupMember VALUES(0,'fixture');

SQL
cp AdminDao.cpp AdminDao.h AdminModel.h LoginDao.cpp LoginDao.h EncryptUtil.h EncryptUtil.cpp "$tmp"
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
#pragma once
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <jdbc/cppconn/exception.h>
struct Logger {
    static Logger& GetInstance(){ static Logger logger; return logger; }
    auto createConnection(){ return DatabaseConnectionPool::instance().acquire(); }
    void error(const std::string&){}
};
CPP
cat >"$tmp/test.cpp" <<'CPP'
#include "AdminDao.h"
#include "LoginDao.h"
#include "EncryptUtil.h"
#include <cassert>
using namespace consoleapp;
int main(){
    const Millis now=1700000000000;
    auto a=[](){ return AdminDao::users("",-1,0,"1",nullptr).rows.at(0); };
    assert(a().state==0 && a().userId=="9");
    assert(a().lastLogin==0 && a().lastLoginRegion.empty());
    AdminDao::event({"","login","app","fixture","",now,0,100});
    assert(a().lastLogin==now && a().lastLoginRegion.empty());
    AdminDao::event({"","login","app","FIXTURE","",now+2,0,100,0,"中国 / 江苏省 / 南京市"});
    AdminDao::event({"","login","app","fixture","",now+1,0,100,0,"older"});
    AdminDao::event({"","login","app","fixture","",now+3,0,101});
    AdminDao::event({"","login","app","closed","",now+4,0,100,0,"other"});
    auto account=a();
    assert(account.lastLogin==now+2 && account.lastLoginRegion=="中国 / 江苏省 / 南京市");
    assert(account.region=="region" && account.ban.reason.empty());
    const auto events=AdminDao::events("login","fixture",0);
    assert(events.total==4 && events.rows.at(0).loginRegion.empty());
    assert(events.rows.at(2).loginRegion==account.lastLoginRegion && events.rows.at(2).reason.empty());
    AdminDao::event({"","login","app","fixture","",now+5,0,100});
    assert(a().lastLogin==now+5 && a().lastLoginRegion.empty());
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
    OpenSslEncryptUtil encrypt;
    LoginDao login;
    auto reset=[&](std::string id,std::string version,bool online,Millis step=0){
        auto salt=encrypt.generateSalt();
        return AdminDao::resetPassword(id,version,{"","resetPassword","test","","support",now,0,0,step},
            encrypt.sha256Encrypt("123456",salt),salt,[&](const std::string& name){
                assert(name=="fixture"); return !online;
            });
    };
    assert(!reset("2","7",false));
    assert(!reset("1","10",true));
    assert(!reset("1","9",false));
    assert(login.isSessionActive("fixture",10));
    assert(reset("1","10",false));
    auto credentials=login.loginAccount("fixture");
    assert(credentials.sessionVersion==11 && !login.isSessionActive("fixture",10));
    assert(credentials.password!="123456" && encrypt.verifyPassword("123456",credentials.password,credentials.salt));
    assert(!login.createSession("fixture",10) && !login.changePassword("fixture","invalid",10));
    rejected=false;
    try { reset("1","11",false,1234); } catch(...) { rejected=true; }
    assert(rejected && login.loginAccount("fixture").salt==credentials.salt);
    assert(reset("1","11",false) && login.loginAccount("fixture").salt!=credentials.salt);
    assert(login.createSession("fixture",12)==13);
    ban.otpStep=0;
    assert(!AdminDao::change("1","13",ban).empty());
    assert(!reset("1","14",false));
    assert(AdminDao::events("audit","fixture",0).rows.at(1).kind=="resetPassword");
    assert(!login.recoverPassword(login.loginAccount("fixture"),"invalid","salt"));
    assert(AdminDao::change("1","14",release)=="fixture");
    const auto old=login.loginAccount("FIXTURE");
    assert(old.canonical=="fixture");
    auto salt=encrypt.generateSalt();
    const auto digest=encrypt.sha256Encrypt("recovered",salt);
    assert(!login.recoverPassword(credentials,digest,salt));
    assert(login.recoverPassword(old,digest,salt));
    assert(!login.recoverPassword(old,digest,salt));
    auto fresh=login.loginAccount("fixture");
    assert(fresh.sessionVersion==old.sessionVersion+1 && !login.isSessionActive("fixture",old.sessionVersion));
    assert(encrypt.verifyPassword("recovered",fresh.password,fresh.salt));
    auto db=DatabaseConnectionPool::instance().acquire();
    std::unique_ptr<sql::Statement> stmt(db->createStatement());
    stmt->execute("INSERT INTO login(id,userAccount,isBan,sessionVersion) VALUES(3,'banned',1,8)");
    auto open=AdminDao::safety();
    assert(AdminDao::mediaLease());
    assert(open.phase==0 && !open.generation);
    AdminSafetyModel clearing{1,2,now,std::string(512,'a')};
    AdminEventModel start{"","safetyStart","test","","",now};
    start.otpStep=1234;
    rejected=false;
    try { AdminDao::transition(open,clearing,start); } catch(...) { rejected=true; }
    assert(rejected && AdminDao::safety().phase==0 && login.isSessionActive("fixture",fresh.sessionVersion));
    start.otpStep=0;
    assert(AdminDao::transition(open,clearing,start));
    assert(!AdminDao::mediaLease());
    assert(!AdminDao::transition(open,clearing,start));
    assert(!login.isSessionActive("fixture",fresh.sessionVersion));
    assert(!AdminDao::transition(clearing,open,start));
    unsigned table=0;
    for(int i=0;i<4;i++) assert(!AdminDao::clearChatBatch(table));
    assert(table==3 && AdminDao::safety().phase==2);
    // Simulate restart after the first thousand private messages.
    table=0;
    while(!AdminDao::clearChatBatch(table)) {}
    auto locked=clearing;
    locked.phase=1;
    assert(AdminDao::transition(clearing,locked,{"","safetyCleared","system","","",now}));
    open=locked;
    open.phase=0;
    assert(AdminDao::transition(locked,open,{"","safetyStop","test","","",now}));
    assert(AdminDao::mediaLease());
    assert(AdminDao::safety().generation==now && AdminDao::safety().phase==0);
    assert(login.loginAccount("banned").isBan==1 && login.loginAccount("closed").isBan==2);
    assert(login.loginAccount("fixture").password==fresh.password);
    rejected=false;
    table=0;
    try {AdminDao::clearChatBatch(table);} catch(...) {rejected=true;}
    assert(rejected);

    stmt->execute("INSERT INTO login(id,userAccount,isBan,sessionVersion) VALUES(4,'reporter',0,2),(5,'subject',0,9)");
    auto submit=[&](std::string target) {
        return AdminDao::submitReport("reporter",target,"骚扰辱骂","说明 <img> 📨",now);
    };
    assert(submit("REPORTER")==ReportResult::unavailable);
    assert(submit("missing")==ReportResult::unavailable);
    assert(submit("closed")==ReportResult::unavailable);
    assert(submit("subject")==ReportResult::accepted);
    assert(submit("Subject")==ReportResult::duplicate);
    assert(AdminDao::pendingReports()==1);
    auto r=AdminDao::reports(false,0).rows.at(0);
    assert(r.reporter=="reporter" && r.target=="subject" && r.targetId=="5");
    assert(r.description=="说明 <img> 📨" && r.category=="骚扰辱骂" && r.created==now);
    AdminEventModel dismiss{"","dismissReport","test","","insufficient",now+10};
    assert(AdminDao::change("4","2",dismiss,r.id).empty());
    assert(AdminDao::change("5","8",dismiss,r.id).empty());
    assert(AdminDao::change("5","9",dismiss,r.id)=="subject");
    assert(AdminDao::change("5","9",dismiss,r.id).empty());
    assert(AdminDao::pendingReports()==0);
    assert(AdminDao::reports(true,0).rows.at(0).decision=="dismiss");
    assert(submit("subject")==ReportResult::accepted);
    r=AdminDao::reports(false,0).rows.at(0);
    rejected=false;
    ban.otpStep=1234; // deliberately fail audit after updating the report and account
    try { AdminDao::change("5","9",ban,r.id); } catch(...) {rejected=true;}
    assert(rejected && AdminDao::pendingReports()==1);
    ban.otpStep=0;
    ban.expires=now+60000;
    assert(AdminDao::change("5","9",ban,r.id)=="subject");
    assert(AdminDao::pendingReports()==0);
    const auto history=AdminDao::reports(true,0);
    assert(history.total==2 && history.rows.back().decision=="ban" && history.rows.back().expires==ban.expires);
    const auto subject=AdminDao::users("",-1,0,"5",nullptr).rows.at(0);
    assert(subject.state==1 && subject.version=="10" && subject.ban.expires==ban.expires);
    assert(AdminDao::events("penalty","subject",0).total==1);
    assert(AdminDao::events("audit","subject",0).total==2);
    for(int i=2;i<20;i++) {
        assert(submit("subject")==ReportResult::accepted);
        assert(AdminDao::change("5","10",dismiss,AdminDao::reports(false,0).rows.at(0).id)=="subject");
    }
    assert(submit("subject")==ReportResult::limited);
}
CPP
${CXX:-c++} -std=c++17 -I"$JDBC_PREFIX/include" -L"$JDBC_PREFIX/lib64" -L"$JDBC_PREFIX/lib" \
  -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" \
  "$tmp/AdminDao.cpp" "$tmp/LoginDao.cpp" "$tmp/EncryptUtil.cpp" "$tmp/test.cpp" -lmysqlcppconn -lcrypto -o "$tmp/check"
TEST_SCHEMA="$schema" "$tmp/check"

for table in chatrecord groupMessage groupConversations groupMsgRead conversations private_chat_history_visibility voiceTranscription; do
  test "$(db "$schema" -N -e "SELECT COUNT(*) FROM $table")" = 0
done
for table in groupResource moment userinfo friendrelation groupMember; do
  test "$(db "$schema" -N -e "SELECT COUNT(*) FROM $table")" = 1
done
db "$schema" < sql/admin_safety.sql
test "$(db "$schema" -N -e "SELECT generation FROM admin_safety")" = 1700000000000
