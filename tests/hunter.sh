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
export BIGCHAT_GAME_PACK_DIR="$tmp/games"
mkdir -p "$tmp/games/another"
cp -R game_packs/bug_hunter "$tmp/games/"
cp -R game_packs/bug_hunter/base "$tmp/games/another/copied"
db "$TEST_SCHEMA" <<'SQL'
CREATE TABLE login(id BIGINT UNSIGNED PRIMARY KEY,userAccount VARCHAR(50) UNIQUE,isBan INT);
CREATE TABLE userinfo(userName VARCHAR(50) UNIQUE,nickName VARCHAR(64));
CREATE TABLE friendrelation(status INT,fromUserId VARCHAR(50),toUserId VARCHAR(50));
CREATE TABLE userBlock(blockerUserName VARCHAR(50),blockedUserName VARCHAR(50));
INSERT INTO login VALUES (1,'alice',0),(2,'bob',0),(3,'cathy',0),(4,'banned',1);
ALTER TABLE login ADD sessionVersion BIGINT UNSIGNED NOT NULL DEFAULT 7;
INSERT INTO userinfo VALUES ('alice','A'),('bob','B'),('cathy','C');
INSERT INTO friendrelation VALUES (1,'bob','alice');
SQL
db "$TEST_SCHEMA" <sql/points.sql
db "$TEST_SCHEMA" <sql/bug_hunter.sql
db "$TEST_SCHEMA" <sql/bug_hunter.sql
db "$TEST_SCHEMA" <sql/game_ops.sql
db "$TEST_SCHEMA" <sql/hunter_082.sql
db "$TEST_SCHEMA" <sql/game_ops.sql
db "$TEST_SCHEMA" <sql/hunter_082.sql
db "$TEST_SCHEMA" -e "INSERT INTO point_wallet VALUES(1,500),(2,0),(3,1000)"
cat >"$tmp/main.cc" <<'CPP'
#include "PointsModel.h"
#include "GamePacks.h"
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
sed -n '/^Number clockMs/,/^}/p' SqlAccess.inl >>"$tmp/main.cc"
sed -n '/^void check(bool/,/^PointGiftModel loadGift/{ /^PointGiftModel loadGift/!p; }' PointsDao.cpp >>"$tmp/main.cc"
sed -n '/^string resolve(/,/^}/p' PointsDao.cpp >>"$tmp/main.cc"
sed -n '/^void valid(/,/^#include "HunterService.inl"/p' PointsService.cpp >>"$tmp/main.cc"
cat >>"$tmp/main.cc" <<'CPP'
#include "HunterSession.inl"
#include "GameRelease.inl"
#include "GameOpsDao.inl"
#include "GameOpsService.inl"
#include "HunterSeason.inl"
#include "HunterDao.inl"
int main(int argc,char** argv){
    Db* db=mysql_init(nullptr);
    assert(argc==2 && mysql_real_connect(db,"localhost","root","",getenv("TEST_SCHEMA"),0,getenv("TEST_MYSQL_SOCKET"),0));
    Json::Value q,out;std::cin>>q;
    try {
        exec(*db,"START TRANSACTION");
        if(q["op"]=="session"){
            gameauth::save(*db,"alice",7,"fixture1");
            assert(gameauth::actor(*db,"fixture1")=="alice");
            gameauth::save(*db,"alice",7,"fixture2");
            assert(gameauth::actor(*db,"fixture1").empty());
            assert(gameauth::actor(*db,"fixture2")=="alice");
            exec(*db,"UPDATE login SET sessionVersion=8 WHERE id=1");
            assert(gameauth::actor(*db,"fixture2").empty());
            out["code"]=100;
        }else if(q["op"]=="games"){
            q["op"]=q["operation"];auto req=gameapi::command(q,string(argv[1])=="admin"?"ops":"");
            out=gameapi::reply(req,ops::run(*db,req));
        }else{
        Command c;c.op="hunter";c.actor=argv[1];parseHunter(q,c);
        Result result;string user;
        resolve(*db,c,result,user);
        hunter(*db,c,result);
        out=hunterReply(result);
        }
        exec(*db,"COMMIT");
    }catch(int code){mysql_rollback(db);out["code"]=code;}
    std::cout<<out;mysql_close(db);
}
CPP
c++ -std=c++17 -I. -I"$MYSQL_PREFIX/include/mysql" -L"$MYSQL_PREFIX/lib" -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/main.cc" -lmysqlclient -ljsoncpp -I/opt/homebrew/opt/openssl@3/include -L/opt/homebrew/opt/openssl@3/lib -lcrypto -o "$tmp/request"
python3 - "$tmp/request" <<'PY'
import json,sys,subprocess,os,concurrent.futures
if os.getenv("HUNTER_DYLIBS"): os.environ["DYLD_LIBRARY_PATH"]=os.environ["HUNTER_DYLIBS"]
def query(sql):
    return subprocess.check_output([os.environ["MYSQL_PREFIX"]+"/bin/mysql","--no-defaults","--socket="+os.environ["TEST_MYSQL_SOCKET"],"-uroot","-N",os.environ["TEST_SCHEMA"],"-e",sql],text=True).strip()
def call(user,action,**q):
    q.setdefault("account",user)
    return json.loads(subprocess.check_output([sys.argv[1],user],input=json.dumps(dict(q,action=action)),text=True))
assert call("alice","fixture",op="session")["code"]==100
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
def ops(op, admin=True, game="bug_hunter", **params):
    body=dict(op="games",game=game,**params)
    # Wire wrapper for testing public and management requests separately.
    body["operation"]=op
    return json.loads(subprocess.check_output([sys.argv[1],"admin" if admin else "app"],input=json.dumps(body),text=True))
assert ops("detail",False)["code"]==403
assert ops("publish",False)["code"]==403
assert ops("detail",game="another")["invalid"]==["copied"]
assert ops("manifest",False,game="../another")["code"]==400
assert {c["game"] for c in ops("index")["channels"]}=={"bug_hunter","another"}
detail=ops("detail")
assert not detail["invalid"],detail["invalid"]
packs={v["folder"]:v for v in detail["candidates"]}
def publish(folder,head):
    return ops("publish",head=head,folder=folder,digest=packs[folder]["digest"],tuning=[])
with concurrent.futures.ThreadPoolExecutor(2) as ex:
    assert sorted(ex.map(lambda _:publish("base",0)["code"],range(2)))==[100,409]
assert publish("phantom",0)["code"]==409
assert publish("phantom",1)["current"]["revision"]==2
assert ops("manifest",False,game="another")["current"]["revision"]==0
def act(a,ver,**params):return call("alice",a,client=7,release=ver,**params)
assert act("load",1)["code"]==428
assert call("alice","load",client=6,release=2)["code"]==426
assert len(call("alice","load")["catalog"])==3
query("UPDATE point_wallet SET balance=1500 WHERE owner_id=1")
gift=dict(amount=688,key="d"*32,rev=9,value=4)
assert act("buy",2,**gift)["balance"]==812
assert act("buy",2,**gift)["balance"]==812
assert act("hero",2,rev=10,value=3)["player"]["hero"]==3
assert act("stage",2,rev=11,value=3)["code"]==100
assert act("start",2,rev=12)["code"]==100
tuning=[dict(group="stages",key="bonus",index=2,value=1000),dict(group="goods",key="active",index=3,value=False)]
assert ops("tune",head=2,tuning=tuning)["current"]["revision"]==3
assert ops("tune",head=3,tuning=[dict(group="goods",key="price",index=0,value=-1)])["code"]==400
query("UPDATE bh_player SET started_ms=started_ms-186000 WHERE owner_id=1")
assert act("finish",2,**dict(run2,rev=13))["earned"][0]==806
assert act("stage",3,rev=14,value=4)["player"]["stage"]==4
assert act("load",3)["player"]["hero"]==3
assert call("bob","buy",release=3,client=7,amount=688,value=4,rev=0,key="c"*32)["code"]==409
assert ops("rollback",head=3,revision=1)["current"]["revision"]==4
assert len(act("load",4)["player"]["records"])==3
assert ops("rollback",head=4,revision=2)["current"]["revision"]==5
assert act("load",5)["player"]["items"]==[1,4]
assert act("load",5)["player"]["stage"]==4
assert ops("chunk",False,revision=5,offset=0,hash="0"*64)["code"]==404
assert ops("detail")["sales"]>=2
assert ops("detail",game="another")["sales"]==0
assert publish("awakening",5)["current"]["revision"]==6
assert act("load",6)["code"]==426
for group,key,index,value in [("goods","active",4,True),("stages","difficulty",2,300),("stages","pace",2,60),("stages","mechanic",0,8)]:
    assert ops("tune",head=6,tuning=[dict(group=group,key=key,index=index,value=value)])["code"]==400
def request(action,**args):
    return call("alice",action,client=8,release=6,**args)
def send(action,**args):
    return request(action,rev=request("load")["player"]["rev"],**args)
p=request("load")["player"]
assert p["season"]["best"]["3-0"]==100 and 5 in p["items"]
assert send("stage",value=1,tier=2)["code"]==412
assert send("stage",value=4,tier=1)["code"]==412
assert send("stage",value=1,tier=1)["code"]==100
def run(tier,mode=0,t=185,progress=100):
    p=send("start")["player"]
    query("UPDATE bh_player SET started_ms=started_ms-200000 WHERE owner_id=1")
    payload=dict(params,ticket=p["season"]["ticket"],rev=p["rev"],seconds=t,progress=progress)
    assert request("finish",**dict(payload,ticket="0"*32))["code"]==409
    with concurrent.futures.ThreadPoolExecutor(3) as ex:
        results=list(ex.map(lambda _:request("finish",**payload),range(3)))
    assert all(v["code"]==100 for v in results),results[0].get("code")
    assert results[0]==results[1]==results[2]
    s=results[0]["player"]["season"]
    assert len(s["loot"])==4+(1<<tier if progress==100 else 0)+(t//60 if mode==2 else 0)
    assert s["loot"][0]["slot"]==0
    return s
run(1)
assert send("stage",value=2,tier=2)["code"]==412
assert send("stage",value=1,tier=2)["code"]==100
s=run(2)
assert s["best"]["1-2"]==100 and len(s["bag"])==14
assert query("SELECT COUNT(*) FROM bh_run")=="2"
assert send("master",value=1)["player"]["season"]["master"]["1"]==1
assert send("claim",value=1)["code"]==100
assert send("claim",value=1)["code"]==412
assert send("forge",value=1)["player"]["season"]["bag"][0]["plus"]==1
assert send("equip",value=1)["code"]==100
assert send("lock",value=1)["code"]==100
assert send("salvage",value=3)["code"]==400
assert send("best",value=0)["code"]==100
assert send("stage",mode=1,value=1)["code"]==100
run(0,1,180)
assert send("stage",mode=2,value=1)["code"]==100
run(0,2,185,80)
for i in (1,2):assert request("world",mode=i)["rows"][0]["self"]
assert request("load")["player"]["cleared"]==3
assert ops("suspend",owner="1")["code"]==100
assert request("load")["code"]==403
assert ops("restore",owner="1")["code"]==100
for _ in range(2):assert ops("mail",owner="1",key="d"*32,title="QA",gold=100)["code"]==100
mail=request("load")["player"]["season"]["mail"]
assert len(mail)==1
assert send("mail",value=mail[0]["id"])["code"]==100
assert send("mail",value=mail[0]["id"])["code"]==412
# Exercise 50-level persistence, cap and deterministic crafting under the same lock.
query("UPDATE bh_player SET gold=500000,xp=500000,chips=150 WHERE owner_id=1")
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.level',49,'$.parts',500) WHERE owner_id=1")
assert send("upgrade")["player"]["level"]==50
assert send("upgrade")["code"]==412
assert request("load")["player"]["level"]==50
for i in range(2,16):
    assert send("forge",value=1)["player"]["season"]["bag"][0]["plus"]==i
assert send("forge",value=1)["code"]==412
bag=request("load")["player"]["season"]["bag"]
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.bag[1].quality',1,'$.bag[2].quality',1,'$.bag[3].quality',1,"
      "'$.bag[1].on',0,'$.bag[2].on',0,'$.bag[3].on',0) WHERE owner_id=1")
bag=request("load")["player"]["season"]["bag"]
quality=next(i for i in range(5) if sum(x["quality"]==i and not x["on"] and not x["lock"] for x in bag)>=3)
merged=send("merge",value=quality)["player"]["season"]["bag"]
assert len(merged)==len(bag)-2 and merged[-1]["quality"]==quality+1
assert send("salvage",value=2)["code"] in [100,412]
assert request("load")["player"]["season"]["bag"][0]["plus"]==15
assert send("buy",key="e"*32,value=3,amount=98)["code"]==100
assert send("wear",value=3)["player"]["season"]["wear"]["trail"]==0
assert send("wear",value=3)["player"]["season"]["wear"]["trail"]==3
print("Season 8 OK / tiers, idempotency, gear, task, leaderboards, mail, ban")
assert publish("companion",6)["current"]["revision"]==7
assert call("alice","load",client=8,release=7)["code"]==426
def current(action,**args):
    return call("alice",action,client=9,release=7,**args)
request=current
p=request("load")["player"]
assert p["season"]["pet"]==1 and len(p["records"])==10
assert send("pet",value=1)["code"]==412
assert send("stage",value=1,tier=0)["code"]==100
p=send("start")["player"]
query("UPDATE bh_player SET started_ms=started_ms-205000 WHERE owner_id=1")
ticket=dict(params,ticket=p["season"]["ticket"],rev=p["rev"])
assert request("finish",**ticket)["code"]==412
ticket["seconds"]=200
r=request("finish",**ticket)
assert r==request("finish",**ticket) and r["player"]["season"]["food"]==7
assert r["player"]["season"]["times"]["1-0"]==200
with concurrent.futures.ThreadPoolExecutor(2) as ex:
    replies=list(ex.map(lambda _: request("pet",value=1,rev=r["player"]["rev"]),range(2)))
assert sorted(x["code"] for x in replies)==[100,409]
p=request("load")["player"]
assert p["gold"]==r["player"]["gold"]-175 and p["season"]["pet"]==2 and p["season"]["food"]==4
assert send("pet",value=1)["code"]==412
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.bag',JSON_ARRAY()) WHERE owner_id=1")
assert send("stage",value=4,tier=0)["code"]==100 and send("start")["code"]==412
def bob(action,**args):
    return call("bob",action,client=9,release=7,**args)
fresh=bob("load")["player"]
assert fresh["cleared"]==0 and not fresh["season"].get("pet")
assert bob("pet",rev=fresh["rev"],value=1)["code"]==412
started=bob("start",rev=fresh["rev"])["player"]
query("UPDATE bh_player SET started_ms=started_ms-205000 WHERE owner_id=2")
first=dict(params,seconds=201,ticket=started["season"]["ticket"],rev=started["rev"])
assert bob("finish",**dict(first,seconds=50,progress=20,elites=1,drops=[0]*6,kills=10))["code"]==412
result=bob("finish",**first)
assert result==bob("finish",**first)
assert result["player"]["season"]["hatched"] and bob("load")["player"]["season"]["pet"]==1
# Equip an isolated fixture and verify the expanded progress columns across logins.
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.bag',JSON_ARRAY(JSON_OBJECT('id',1,'slot',0,'quality',2,'on',CAST('true' AS JSON),'plus',10,'lock',CAST('false' AS JSON),'affix',0))) WHERE owner_id=1")
for chapter,duration in enumerate([240,255,270,285,285,285,285],4):
    assert send("stage",value=chapter,tier=0)["code"]==100
    started=send("start")["player"]
    query("UPDATE bh_player SET started_ms=started_ms-400000 WHERE owner_id=1")
    final=dict(params,rev=started["rev"],ticket=started["season"]["ticket"],seconds=duration+12,kills=525,elites=3,drops=[2,3,2,1,1,3])
    assert request("finish",**dict(final,seconds=duration-1))["code"]==412
    if chapter==10:assert request("finish",**dict(final,seconds=duration+76))["code"]==412
    assert request("finish",**final)["code"]==100
    saved=request("load")["player"]
    assert saved["stage"]==chapter and saved["cleared"]==chapter and saved["records"][chapter-1]==100
    assert saved["season"]["pet"]==2 and saved["season"]["fed"]==9
def lab(action="load",**args):
    return call("alice",action,client=10,release=7,**args)
def change(action,value):
    return lab(action,value=value,rev=lab()["player"]["rev"])
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.parts',16,'$.food',10,'$.pet',5) WHERE owner_id=1")
fresh=lab()["player"]
assert fresh["season"]["lab93"] and "lab93" not in request("load")["player"]["season"]
assert change("partner",4)["code"]==412 and change("partner",3)["player"]["season"]["partner"]==3
assert change("specialize",0)["player"]["season"]["specs"][str(fresh["hero"])]==1
assert change("presetSave",0)["code"]==100
assert change("presetLoad",0)["code"]==100
before=lab()["player"]
with concurrent.futures.ThreadPoolExecutor(2) as ex:
    results=list(ex.map(lambda _: lab("ascend",value=0,rev=before["rev"]),range(2)))
assert sorted(r["code"] for r in results)==[100,409]
after=lab()["player"]
assert after["gold"]==before["gold"]-500 and after["season"]["stars"]==1 and after["season"]["food"]==0
assert change("ascend",1)["code"]==412
assert change("lock",1)["code"]==100 and change("reroll",1)["code"]==412
assert change("lock",1)["code"]==100
new=change("reroll",1)["player"]["season"]
assert new["parts"]==8 and new["bag"][0]["affix"]!=0
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.bag',JSON_ARRAY()) WHERE owner_id=1")
assert change("presetLoad",0)["code"]==412
print("Growth OK / concurrent ascension, specialization, partners, reroll and missing presets")
assert publish("singularity",7)["current"]["revision"]==8
assert call("alice","load",client=10,release=8)["code"]==426
def latest(action,**args):
    return call("alice",action,client=11,release=8,**args)
request=latest
old=request("load")["player"]
assert old["cleared"]==10 and old["records"]==[100]*10+[0]*4 and old["season"]["stars"]==1
assert send("stage",value=11,tier=0)["code"]==100 and send("start")["code"]==412
items=[dict(id=i+1,slot=i,quality=2,on=True,plus=13,lock=False,affix=0) for i in range(2)]
query("UPDATE bh_season SET payload=JSON_SET(payload,'$.bag',CAST('"+json.dumps(items)+"' AS JSON)) WHERE owner_id=1")
for chapter,duration in enumerate([290,295,300,310],11):
    assert send("stage",value=chapter,tier=0)["code"]==100
    started=send("start")["player"]
    query("UPDATE bh_player SET started_ms=started_ms-400000 WHERE owner_id=1")
    final=dict(params,rev=started["rev"],ticket=started["season"]["ticket"],seconds=duration+12,kills=710,elites=3,drops=[2,3,2,1,1,3])
    assert request("finish",**dict(final,seconds=duration-1))["code"]==412
    done=request("finish",**final)
    assert done["code"]==100 and done==request("finish",**final),done
    saved=request("load")["player"]
    assert saved["cleared"]==chapter and saved["records"][chapter-1]==100 and saved["season"]["mats"][str(chapter)]>0
for key,value in [("mechanic",15),("reinforce",17),("slot",7)]:
    assert ops("tune",head=8,tuning=[dict(group="stages",key=key,index=13,value=value)])["code"]==400
assert ops("rollback",head=8,revision=7)["current"]["revision"]==9
downgraded=call("alice","load",client=10,release=9)["player"]
assert downgraded["cleared"]==10 and len(downgraded["records"])==10 and 1<=downgraded["stage"]<=10
assert ops("rollback",head=9,revision=8)["current"]["revision"]==10
restored=call("alice","load",client=11,release=10)["player"]
for field in ("cleared","records","gold","items"):
    assert restored[field]==saved[field],field
for field in ("mats","bag","pet","stars","best"):
    assert restored["season"][field]==saved["season"][field],field
# Optionally replay actual Godot --campaign metrics through the same settlement path.
import os
if os.getenv("HUNTER_CAMPAIGN_LOG"):
    request=lambda action,**kw: call("alice",action,client=11,release=10,**kw)
    seen=set()
    with open(os.environ["HUNTER_CAMPAIGN_LOG"]) as runs:
        for line in runs:
            if not line.startswith("CAMPAIGN ["):continue
            chapter,tier,outcome,seconds,kills,elites,drops,_,_=json.loads(line.split(" ",1)[1])
            assert outcome=="victory" and (chapter,tier) not in seen
            assert send("stage",value=chapter,tier=tier)["code"]==100,(chapter,tier)
            started=send("start")["player"]
            query("UPDATE bh_player SET started_ms=started_ms-400000 WHERE owner_id=1")
            final=dict(params,rev=started["rev"],ticket=started["season"]["ticket"],seconds=int(seconds),kills=kills,elites=elites,drops=drops)
            done=request("finish",**final)
            assert done["code"]==100,(chapter,tier,done["code"])
            seen.add((chapter,tier))
    assert seen=={(c,t) for c in range(1,15) for t in range(3)}
    print("All 42 Godot runs settled successfully")
assert publish("arsenal",10)["current"]["revision"]==11
assert call("alice","load",client=11,release=11)["code"]==426
def supply(action,**args):
    return call("alice",action,client=12,release=11,**args)
query("UPDATE point_wallet SET balance=1000 WHERE owner_id=1")
for sku,price,gold,parts,chips in [(12,38,1200,0,0),(13,68,0,48,0),(14,88,0,0,12),(15,158,1800,60,12)]:
    before=supply("load")
    old=before["player"]
    order=dict(value=sku,amount=price,key=("%032x"%(1000+sku)),rev=old["rev"])
    assert supply("buy",**dict(order,amount=1))["code"]==409
    with concurrent.futures.ThreadPoolExecutor(3) as ex:
        replies=list(ex.map(lambda _:supply("buy",**order),range(3)))
    assert all(reply["code"]==100 for reply in replies),replies
    after=supply("load")
    new=after["player"]
    assert new["items"].count(sku)==1 and after["balance"]==before["balance"]-price
    assert new["gold"]==old["gold"]+gold and new["chips"]==old["chips"]+chips
    assert new["season"]["parts"]==old["season"]["parts"]+parts
    assert supply("buy",**dict(order,key="%032x"%(2000+sku),rev=new["rev"]))["code"]==409
assert publish("nova",11)["current"]["revision"]==12
assert call("alice","load",client=12,release=12)["code"]==426
def nova(action,**kw):
    return call("alice",action,client=13,release=12,**kw)
for sku,hero,price in [(16,6,1588),(17,7,2088),(18,8,2588)]:
    before=nova("load")
    rev=before["player"]["rev"]
    assert before["catalog"][sku-1]["price"]==price
    assert nova("hero",value=hero,rev=rev)["code"]==403
    order=dict(value=sku,amount=price,key="%032x"%(3000+sku),rev=rev)
    query(f"UPDATE point_wallet SET balance={price-1} WHERE owner_id=1")
    assert nova("buy",**order)["code"]==422
    query(f"UPDATE point_wallet SET balance={price} WHERE owner_id=1")
    assert nova("buy",**dict(order,amount=1))["code"]==409
    with concurrent.futures.ThreadPoolExecutor(3) as ex:
        replies=list(ex.map(lambda _:nova("buy",**order),range(3)))
    assert all(r["code"]==100 and r["balance"]==0 for r in replies)
    owned=nova("load")["player"]
    assert owned["items"].count(sku)==1
    assert nova("buy",**dict(order,key="%032x"%(4000+sku),rev=owned["rev"]))["code"]==409
    assert nova("hero",value=hero,rev=owned["rev"])["code"]==100
    assert nova("load")["player"]["hero"]==hero
print("Nova: entitlement, exact prices, concurrency, equip and reload OK")
print("Cloud campaign: chapters 4..14 and end-of-run timer OK")
print("Companion: pinned time, unlock, pet costs, concurrency and gear OK")
print("Hunter integration OK / publish, tune, entitlement, pinned settlement, rollback OK")
PY
if [ -n "${HUNTER_LOCAL_TEST:-}" ]; then "$HUNTER_LOCAL_TEST" "$tmp/request"; fi
