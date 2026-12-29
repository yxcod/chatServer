#!/bin/sh
# Test the real hunter DAO, wallet and service with a local MySQL C adapter.
set -eu
cd "$(dirname "$0")/.."
if [ -n "${HUNTER_DYLIBS:-}" ]; then export DYLD_LIBRARY_PATH="$HUNTER_DYLIBS"; fi
: "${MYSQL_PREFIX:?mysql 8 root}" "${TEST_MYSQL_SOCKET:?isolated socket}"
test -S "$TEST_MYSQL_SOCKET"
export TEST_SCHEMA="hunter_test_$$"
tmp=$(mktemp -d)
db() { "$MYSQL_PREFIX/bin/mysql" --no-defaults --protocol=socket --socket="$TEST_MYSQL_SOCKET" -uroot "$@"; }
db -e "CREATE DATABASE $TEST_SCHEMA CHARACTER SET utf8mb4"
trap 'db -e "DROP DATABASE $TEST_SCHEMA"; rm -rf "$tmp"' EXIT
db "$TEST_SCHEMA" <<'SQL'
CREATE TABLE login(id BIGINT UNSIGNED PRIMARY KEY,userAccount VARCHAR(50) UNIQUE,isBan INT);
CREATE TABLE userinfo(userName VARCHAR(50) UNIQUE,nickName VARCHAR(64));
CREATE TABLE friendrelation(status INT,fromUserId VARCHAR(50),toUserId VARCHAR(50));
CREATE TABLE userBlock(blockerUserName VARCHAR(50),blockedUserName VARCHAR(50));
INSERT INTO login VALUES (1,'alice',0),(2,'bob',0),(3,'cathy',0),(4,'banned',1);
INSERT INTO userinfo VALUES ('alice','A'),('bob','B'),('cathy','C');
INSERT INTO friendrelation VALUES (1,'bob','alice');
SQL
db "$TEST_SCHEMA" <sql/points.sql
db "$TEST_SCHEMA" <sql/bug_hunter.sql
db "$TEST_SCHEMA" <sql/bug_hunter.sql
db "$TEST_SCHEMA" -e "INSERT INTO point_wallet VALUES(1,500),(2,0),(3,1000)"
cat >"$tmp/main.cc" <<'CPP'
#include "PointsModel.h"
#include <mysql.h>
#include <json/json.h>
#include <iostream>
#include <memory>
#include <cassert>
#include <algorithm>
using namespace points;
using Db=MYSQL;
using Args=std::vector<string>;
using std::to_string;
struct Row {
    MYSQL_ROW r;
    int getInt(int n){return std::stoi(r[n-1]);}
    Number getInt64(int n){return std::stoll(r[n-1]);}
};
string col(Row& r,int n){return r.r[n-1];}
void exec(Db& d,string q,const Args& args={}) {
    size_t pos=0;
    for(auto& s:args){
        string a(s.size()*2+1,' ');
        a.resize(mysql_real_escape_string_quote(&d,a.data(),s.data(),s.size(),39));
        pos=q.find('?',pos); q.replace(pos,1,"'"+a+"'"); pos+=a.size()+2;
    }
    if(mysql_query(&d,q.c_str())){std::cerr<<mysql_error(&d)<<std::endl;throw 500;}
}
int write(Db& d,string q,const Args& args){exec(d,q,args);return int(mysql_affected_rows(&d));}
template<class F>void read(Db& d,string q,const Args& args,F f){
    exec(d,q,args);
    std::unique_ptr<MYSQL_RES,decltype(&mysql_free_result)> rows(mysql_store_result(&d),mysql_free_result);
    while(auto raw=mysql_fetch_row(rows.get())){ Row row{raw}; f(row); }
}
string one(Db& d,string q,const Args& args={}){string s;read(d,q,args,[&](Row& r){s=col(r,1);});return s;}
CPP
sed -n '/^Number clockMs/,/^PointGiftModel loadGift/{ /^PointGiftModel loadGift/!p; }' PointsDao.cpp >>"$tmp/main.cc"
sed -n '/^string resolve(/,/^}/p' PointsDao.cpp >>"$tmp/main.cc"
sed -n '/^void valid(/,/^#include "HunterService.inl"/p' PointsService.cpp >>"$tmp/main.cc"
cat >>"$tmp/main.cc" <<'CPP'
#include "HunterDao.inl"
int main(int argc,char** argv){
    Db* db=mysql_init(nullptr);
    assert(argc==2 && mysql_real_connect(db,"localhost","root","",getenv("TEST_SCHEMA"),0,getenv("TEST_MYSQL_SOCKET"),0));
    Json::Value q,out;std::cin>>q;
    try {
        exec(*db,"START TRANSACTION");
        Command c;c.op="hunter";c.actor=argv[1];parseHunter(q,c);
        Result result;string user;
        resolve(*db,c,result,user);
        hunter(*db,c,result);
        out=hunterReply(result);
        exec(*db,"COMMIT");
    }catch(int code){mysql_rollback(db);out["code"]=code;}
    std::cout<<out;mysql_close(db);
}
CPP
c++ -std=c++17 -I. -I"$MYSQL_PREFIX/include/mysql" -L"$MYSQL_PREFIX/lib" -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/main.cc" -lmysqlclient -ljsoncpp -o "$tmp/request"
python3 - "$tmp/request" <<'PY'
import json,sys,subprocess,os,concurrent.futures
if os.getenv("HUNTER_DYLIBS"): os.environ["DYLD_LIBRARY_PATH"]=os.environ["HUNTER_DYLIBS"]
def query(sql):
    return subprocess.check_output([os.environ["MYSQL_PREFIX"]+"/bin/mysql","--no-defaults","--socket="+os.environ["TEST_MYSQL_SOCKET"],"-uroot","-N",os.environ["TEST_SCHEMA"],"-e",sql],text=True).strip()
def call(user,action,**q):
    q.setdefault("account",user)
    return json.loads(subprocess.check_output([sys.argv[1],user],input=json.dumps(dict(q,action=action)),text=True))
assert call("alice","load",account="bob")["code"]==400
assert call("banned","load")["code"]==403
assert call("bob","hero",value=1,rev=0)["code"]==403
buy=dict(value=1,amount=288,key="a"*32,rev=0)
assert call("bob","buy",**buy)["code"]==422
assert call("alice","buy",**dict(buy,amount=1))["code"]==409
with concurrent.futures.ThreadPoolExecutor(6) as ex:
    res=list(ex.map(lambda i:call("alice","buy",**buy),range(6)))
assert all(r["balance"]==212 and r["player"]["items"]==[1] for r in res)
assert query("SELECT COUNT(*) FROM point_entry")=="1"
assert call("alice","buy",**dict(buy,key="b"*32,rev=1))["code"]==409
assert call("alice","buy",**dict(buy,value=3,amount=98,rev=1))["code"]==409
assert call("alice","hero",value=1,rev=1)["player"]["hero"]==1
assert call("alice","invest",rev=1,value=0)["code"]==409
assert call("alice","invest",rev=2,value=7)["code"]==412
assert call("alice","invest",rev=2,value=1)["player"]["talents"][1]==1
assert call("alice","stage",value=2,rev=3)["code"]==412
assert call("alice","start",rev=3)["player"]["rev"]==4
params=dict(rev=4,seconds=185,kills=220,progress=100,gold=999999,elites=2,drops=[1,0,1,1,0,1])
assert call("alice","finish",**params)["code"]==412
query("UPDATE bh_player SET started_ms=started_ms-186000 WHERE owner_id=1")
assert call("alice","finish",**dict(params,drops=[3,0,0,0,0,0]))["code"]==412
settlement=call("alice","finish",**params)
assert settlement["earned"]==[555,12,364] and settlement["player"]["gold"]==555
assert call("alice","finish",**params)["code"]==409
assert call("alice","upgrade",rev=5)["player"]["level"]==2
assert call("alice","stage",rev=6,value=2)["player"]["stage"]==2
restored=call("alice","load")["player"]
assert restored["hero"]==1 and restored["records"]==[100,0,0] and restored["stage"]==2
assert call("alice","start",rev=7)["player"]["rev"]==8
query("UPDATE bh_player SET started_ms=started_ms-186000 WHERE owner_id=1")
run2=dict(rev=8,seconds=184,kills=305,progress=100,elites=3,drops=[2,3,2,1,1,3])
s2=call("alice","finish",**run2)
assert s2["earned"]==[806,17,468] and s2["player"]["records"]==[100,100,0]
assert s2["score"]==75000 and s2["player"]["cleared"]==2
assert call("cathy","load")["code"]==100
# Force an inventory write failure after the ledger insert. Both must roll back.
query("CREATE TRIGGER fail_order BEFORE INSERT ON bh_order FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='expected rollback fixture'")
assert call("cathy","buy",**buy)["code"]==500
query("DROP TRIGGER fail_order")
after=call("cathy","load")
assert after["balance"]==1000 and after["player"]["items"]==[] and after["player"]["rev"]==0
assert query("SELECT COUNT(*) FROM point_entry WHERE owner_id=3")=="0"
assert [r["name"] for r in call("bob","friends")["rows"]]==["A","B"]
assert call("cathy","world")["rows"][0]["played"]==0
query("INSERT INTO userBlock VALUES('alice','bob')")
assert len(call("bob","friends")["rows"])==1 and not call("bob","world")["rows"]
print("Hunter integration OK")
PY
if [ -n "${HUNTER_LOCAL_TEST:-}" ]; then "$HUNTER_LOCAL_TEST" "$tmp/request"; fi
