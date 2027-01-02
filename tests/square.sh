#!/bin/sh
# Run the actual service in isolation against an in-memory SQL adapter.
# SQLite does not reproduce MySQL row locks.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp SquareService.h SquareModel.h PointPosting.inl "$tmp"
sed '/^#include <jdbc/d' SquareService.cpp > "$tmp/square.cpp"
cat > "$tmp/JPushService.h" <<'CPP'
struct JPushService { static void pushToUsers(const std::vector<std::string>&,std::string,std::string,const J&){} };
CPP
cat > "$tmp/DatabaseConnectionPool.h" <<'CPP'
#include <sqlite3.h>
#include <memory>
#include <iostream>
#include <cassert>
#include <string>
#include <vector>


using J=Json::Value;
using std::string;
static sqlite3* db;
static int64_t nowMs=1700000000000;
static void exec(const char* sql){
    char* msg=nullptr;
    if(sqlite3_exec(db,sql,nullptr,nullptr,&msg)!=SQLITE_OK)throw std::runtime_error(msg);
}
namespace sql {
struct ResultSet {
    sqlite3_stmt* stmt;
    struct Text{ string s; string asStdString(){return s;} };
    Text getString(int i){return {reinterpret_cast<const char*>(sqlite3_column_text(stmt,i-1))};}
    bool isNull(int i){return sqlite3_column_type(stmt,i-1)==SQLITE_NULL;}
    int64_t getInt64(int i){return sqlite3_column_int64(stmt,i-1);}
    bool next(){return sqlite3_step(stmt)==SQLITE_ROW;}
};
struct PreparedStatement {
    sqlite3_stmt* stmt=nullptr;
    PreparedStatement(string q){
        auto fix=[&](string a,string b){auto p=q.find(a);if(p!=string::npos)q.replace(p,a.size(),b);};
        fix("ON DUPLICATE KEY UPDATE balance=balance","ON CONFLICT(owner_id) DO NOTHING");
        fix("CONVERT(r.sessionId USING utf8mb4) COLLATE utf8mb4_unicode_ci","r.sessionId");
        fix("LEFT(msgContent,128)","substr(msgContent,1,128)");
        fix("FLOOR((sendTime+28800000)/86400000)","((sendTime+28800000)/86400000)");
        fix("FLOOR((sendTime+28800000)/86400000)","((sendTime+28800000)/86400000)");
        if(q.find("UNIX_TIMESTAMP")!=string::npos) q="SELECT "+std::to_string(nowMs);
        if(q=="SELECT LAST_INSERT_ID()")q="SELECT last_insert_rowid()";
        if(auto i=q.find(" FOR ");i!=string::npos)q.resize(i);
        if(sqlite3_prepare_v2(db,q.c_str(),-1,&stmt,nullptr)!=SQLITE_OK)
            throw std::runtime_error(q+sqlite3_errmsg(db));
    }
    ~PreparedStatement(){sqlite3_finalize(stmt);}
    void setString(int i,const string& s){sqlite3_bind_text(stmt,i,s.c_str(),-1,SQLITE_TRANSIENT);}
    ResultSet* executeQuery(){return new ResultSet{stmt};}
    int executeUpdate(){
        if(sqlite3_step(stmt)!=SQLITE_DONE)throw std::runtime_error(sqlite3_errmsg(db));
        return sqlite3_changes(db);
    }
};
class Connection{
public:
    PreparedStatement* prepareStatement(string q){return new PreparedStatement(q);}
    void setAutoCommit(bool){exec("BEGIN");}
    void commit(){exec("COMMIT");}
    ~Connection(){if(!sqlite3_get_autocommit(db))exec("ROLLBACK");}
};
}
struct DatabaseConnectionPool{
    static DatabaseConnectionPool instance(){return {};}
    auto acquire(){return std::make_unique<sql::Connection>();}
};
CPP
cat >> "$tmp/square.cpp" <<'CPP'
int main(){
 sqlite3_open(":memory:",&db);
 exec(R"(
 CREATE TABLE qx_sq_item(id INTEGER PRIMARY KEY,kind TEXT,owner TEXT,parent INT,stamp INT,state INT,doc TEXT);
 CREATE TABLE qx_sq_edge(owner TEXT,kind TEXT,target TEXT,val TEXT,stamp INT,PRIMARY KEY(owner,kind,target));
 CREATE TABLE qx_sq_chunk(asset TEXT,part INT,owner TEXT,post INT,stamp INT,payload TEXT,PRIMARY KEY(asset,part));
 CREATE TABLE star_outfit(owner_id INT,palette INT,frame INT,bubble INT);
 INSERT INTO star_outfit VALUES(1,3,2,1);
 CREATE TABLE login(id INT PRIMARY KEY,userAccount TEXT,isBan INT);
 INSERT INTO login VALUES(1,'a',0),(2,'b',0),(3,'c',0);
 CREATE TABLE point_wallet(owner_id INTEGER PRIMARY KEY,balance INTEGER DEFAULT 0 CHECK(balance>=0));
 INSERT INTO point_wallet VALUES(2,100);
 CREATE TABLE point_entry(owner_id INT,kind TEXT,delta INT,balance_after INT,gift_id TEXT,request_key TEXT,note TEXT,created_ms INT,UNIQUE(owner_id,request_key));
 CREATE TABLE bh_season(owner_id INT,banned INT,payload TEXT);
 INSERT INTO bh_season VALUES(1,0,'{"shareHero":7,"shareAt":125}');
 CREATE TABLE bh_run(owner_id INT,stage INT,score INT,kills INT,seconds_played INT,progress INT,mode INT,created_ms INT);
 INSERT INTO bh_run VALUES(1,5,4096,200,123,100,0,125);
 CREATE TABLE userinfo(userName TEXT,nickName TEXT,avatar TEXT);
 INSERT INTO userinfo VALUES('a','Alice',''),('b','Bob',''),('c','Carol','');
 CREATE TABLE groupChat(groupId TEXT,creatorId TEXT,isActive INT);
 INSERT INTO groupChat VALUES('1234','a',1),('4567','c',1);
 CREATE TABLE qx_flash_room(id INTEGER,creator TEXT,state TEXT,expires INTEGER,meta TEXT);
 INSERT INTO qx_flash_room VALUES(77,'a','live',1900000000000,'{"valid":1800000000000,"owner":"a","invite":"testInvite"}');
 CREATE TABLE userBlock(blockerUserName TEXT,blockedUserName TEXT);
 )");
 auto call=[](string actor,string op,J b=J(),int expected=100){
 b["op"]=op; try{auto out=square::Service::handle(b,actor,actor=="admin");assert(expected==100);return out;}
 catch(int e){if(e!=expected)std::cerr<<op<<" unexpected "<<e<<" expected "<<expected<<"\n";assert(e==expected);return J();}};
 auto execBalance=[](int id){sqlite3_stmt* s=nullptr;sqlite3_prepare_v2(db,"SELECT balance FROM point_wallet WHERE owner_id=?",-1,&s,nullptr);sqlite3_bind_int(s,1,id);assert(sqlite3_step(s)==SQLITE_ROW);int amount=sqlite3_column_int(s,0);sqlite3_finalize(s);return amount;};
 J follow;follow["kind"]="follow";follow["target"]="a";follow["val"]="special";call("b","edge",follow);
 J p;p["category"]="游戏";p["body"]="今天通关";p["nonce"]="one";p["tags"].append("游戏");p["options"].append("选项一");p["options"].append("选项二");
 auto id=call("a","publish",p)["id"];assert(id.asInt()>0);assert(call("a","publish",p)["id"]==id);
 assert(call("b","badge")["unread"]==1);assert(call("c","feed")["rows"].size()==1);
 J t;t["id"]=id;t["target"]="a";t["nonce"]="abcd1234abcd1234abcd1234";t["gift"]=2;t["price"]=18;
 call("a","tip",t,403);call("b","tip",t);assert(call("b","tip",t)["repeated"]==true);
 assert(call("b","tipInfo",t)["balance"]==82);
 assert(execBalance(1)==18);
 t["price"]=1;call("b","tip",t,409);
 t["nonce"]="1234abcd1234abcd1234abcd";call("b","tip",t,409);
 t["price"]=520;t["gift"]=5;nowMs+=4000;call("b","tip",t,422);
 assert(execBalance(2)==82 && execBalance(1)==18);
 J rules;rules["reason"]="test";rules["kind"]="tip";
 auto audit=call("admin","list",rules);assert(audit["rows"].size()==1&&audit["rows"][0]["price"]==18);
 rules["config"]=audit["config"];rules["config"]["tips"]=false;call("admin","config",rules);
 t["gift"]=0;t["price"]=1;call("b","tip",t,409);
 rules["config"]["tips"]=true;rules["config"]["tipCap"]=18;call("admin","config",rules);call("b","tip",t,429);
 rules["config"]["tipCap"]=2000;call("admin","config",rules);
 exec("CREATE TRIGGER reject_credit BEFORE INSERT ON point_entry WHEN NEW.kind='grant' BEGIN SELECT RAISE(ABORT,'test failure'); END;");
 bool failed=false;try{call("b","tip",t);}catch(const std::runtime_error&){failed=true;}
 assert(failed&&execBalance(2)==82&&execBalance(1)==18);exec("DROP TRIGGER reject_credit");
 assert(call("admin","list",rules)["rows"].size()==1);
 J author;author["target"]="a";author["kind"]="official";author["val"]="社区运营";author["reason"]="test";
 call("b","author",author,400);call("admin","author",author);
 J profile;profile["cover"]=3;profile["bio"]="生活记录";profile["official"]="fake";call("a","profile",profile);
 auto user=call("b","people",author)["author"]; assert(user["bio"]=="生活记录" && user["official"]=="社区运营" && user["level"]==1);
 assert(user["palette"]==3&&user["frame"]==2);
 profile["fx"]=false;call("a","profile",profile);assert(!call("b","people",author)["author"].isMember("frame"));
 assert(call("a","lastRun")["run"]["hero"]==7);call("c","lastRun",J(),404);
 J game;game["nonce"]="run";game["category"]="游戏";game["runAt"]=124;call("a","publish",game,409);
 game["runAt"]=125;game["run"]["score"]=9999;J gameRef;gameRef["id"]=call("a","publish",game)["id"];
 assert(call("b","detail",gameRef)["item"]["run"]["score"]==4096);
 J ref;ref["id"]=id;J v=ref;v["kind"]="vote";v["choices"].append(0);
 call("b","act",v);call("b","act",v);assert(call("c","detail",ref)["item"]["votes"]["0"]==1);
 v["kind"]="like";v["val"]="赞";call("b","act",v);call("b","act",v);
 assert(call("c","detail",ref)["item"]["likes"]==1);
 auto rank=call("a","people")["author"];assert(rank["xp"].asInt()==11 && rank["level"]==2);
 assert(!call("b","people",author)["author"].isMember("xp"));
 J c=ref;c["body"]="好棒";c["nonce"]="reply";call("b","comment",c);assert(call("a","detail",ref)["rows"].size()==1);
 J r;r["source"]=id;r["category"]="游戏";r["nonce"]="r";auto rid=call("b","publish",r)["id"];J rt;rt["id"]=rid;
 assert(call("c","detail",rt)["item"]["original"]["body"]=="今天通关");
 p["id"]=id;p["private"]=true;p["nonce"]="edit";call("c","publish",p,403);call("a","publish",p);
 assert(call("a","people")["author"]["xp"].asInt()==3);
 call("c","detail",ref,404);assert(!call("c","detail",rt)["item"].isMember("original"));call("b","detail",ref);
 call("b","delete",ref,403);call("a","delete",ref);call("b","detail",ref,404);
 J cfg;cfg["kind"]="post";cfg["reason"]="test";auto config=call("admin","list",cfg)["config"];config["words"].append("禁止");config["review"]=true;cfg["config"]=config;
 call("admin","config",cfg);J x;x["body"]="禁止";x["category"]="摄影";x["nonce"]="x";call("c","publish",x,422);
 x["body"]="风景";auto pid=call("c","publish",x)["id"];J a;a["id"]=pid;a["kind"]="approve";a["reason"]="test";call("a","detail",a,404);call("b","moderate",a,400);call("admin","moderate",a);call("a","detail",a);
 J f;f["target"]="012345678901234567890";f["data"]="YWJj";call("b","upload",f);
 J file;file["key"]=f["target"];file["type"]="image";file["parts"]=1;x["media"].append(file);x["nonce"]="xx";call("c","publish",x,409);
 f["id"]=pid;call("b","media",f,404);
 x["nonce"]="img";auto photo=call("b","publish",x)["id"];f["id"]=photo;
 call("c","media",f,404);a["id"]=photo;call("admin","moderate",a);
 assert(call("c","media",f)["data"]=="YWJj");
 J block;block["target"]="b";block["kind"]="block";block["val"]="1";call("c","edge",block);
 call("c","media",f,404);block["val"]="";call("c","edge",block);
 J pref;pref["restricted"]=true;pref["personal"]=false;pref["chosen"].append("游戏");call("c","prefs",pref);
 call("c","reset");auto prefs=call("c","init")["prefs"];assert(prefs["restricted"]==true&&prefs["personal"]==false&&prefs["chosen"].empty());
 J report;report["reason"]="spam";report["id"]=photo;call("c","report",report);
 J reports;reports["kind"]="report";assert(call("admin","list",reports)["rows"].size()==1);
 J one;one["ids"].append(photo);one["channel"]="recommend";assert(call("a","feed",one)["rows"].size()==1);
 one["channel"]="city";assert(call("c","feed",one)["rows"].empty());
 J history;history["channel"]="history";v["kind"]="view";v["id"]=photo;v["val"]="1";call("a","act",v);
 ++nowMs;v["id"]=pid;call("a","act",v);
 assert(call("a","feed",history)["rows"][0]["id"]==pid);
 history["before"]=pid;assert(call("a","feed",history)["rows"][0]["id"]==photo);
 J ban;ban["target"]="c";ban["val"]="1";ban["kind"]="ban";ban["reason"]="test";call("admin","author",ban);call("c","upload",f,403);
 J invalid;invalid["kind"]="like";invalid["val"]="arbitrary";invalid["id"]=photo;call("a","act",invalid,400);
 // Exercise all 400 video parts. Use a full final chunk and small fixtures for the others.
 J upload; upload["target"]="video_0123456789012345";upload["type"]="video";upload["data"]="YWJj";
 upload["parts"]=401;call("b","upload",upload,400);
 upload["parts"]=400;upload["type"]="image";call("b","upload",upload,400);
 upload["type"]="video";upload["part"]=400;call("b","upload",upload,400);
 for(int i=0;i<400;++i){
   upload["part"]=i;
   if(i==399)upload["data"]=std::string(524288,'A');
   call("b","upload",upload);
 }
 J vid;vid["category"]="游戏";vid["nonce"]="video";
 file["type"]="video";file["parts"]=401;file["key"]=upload["target"];
 vid["media"].append(file);call("b","publish",vid,400);
 vid["media"][0]["parts"]=400;vid["media"][0]["type"]="image";call("b","publish",vid,400);
 vid["media"][0]["type"]="video";a["id"]=call("b","publish",vid)["id"];
 call("admin","moderate",a);upload["id"]=a["id"];
 assert(call("a","media",upload)["data"].asString().size()==524288);
 upload["part"]=0;upload["target"]="video_12345678901234567";call("b","upload",upload,429);
 rules["config"]["review"]=false;call("admin","config",rules);
 nowMs+=90000000;
 // Exercise private circles through the same handlers used by the clients.
 J h;h["kind"]="create";h["name"]="摄影交流";h["category"]="游戏";h["closed"]=true;
 auto hid=call("a","hub",h)["id"];assert(hid.asInt()>0);
 call("b","hub",h,409);
 J jo;jo["id"]=hid;jo["kind"]="join";call("b","hub",jo);
 J req;req["hub"]=hid;call("b","feed",req,403);
 J p1;p1["category"]="游戏";p1["body"]="问题";p1["hub"]=hid;p1["format"]="提问";p1["nonce"]="ask-one";
 p1["tags"].append("测试话题");
 J piece;piece["target"]="private_media_file_123456";piece["data"]="YWJj";call("a","upload",piece);
 J img;img["type"]="image";img["key"]=piece["target"];img["parts"]=1;p1["media"].append(img);
 auto pid1=call("a","publish",p1)["id"];
 piece["id"]=pid1;call("b","media",piece,404);
 J item;item["id"]=pid1;call("b","detail",item,404);
 J manage;manage["id"]=hid;manage["kind"]="approve";manage["target"]="b";
 call("c","hub",manage,403);call("a","hub",manage);
 assert(call("b","media",piece)["data"]=="YWJj");
 auto stream=call("b","feed",req);assert(stream["rows"].size()==1&&stream["rows"][0]["allowShare"]==false);
 jo["kind"]="sign";call("b","hub",jo);call("b","hub",jo);
 jo["kind"]="members";auto board=call("b","hub",jo)["rows"];assert(board.size()==2&&board[1]["xp"]==5);
 J link;link["kind"]="settings";link["id"]=hid;link["groups"].append("4567");call("a","hub",link,403);
 link["groups"][0]="1234";call("a","hub",link);J ask=jo;ask["kind"]="groupApply";ask["val"]="1234";
 call("c","hub",ask,403);call("b","hub",ask);call("b","hub",ask,429);
 J flash=item;flash["kind"]="flash";flash["room"]=77;call("b","thread",flash,403);call("a","thread",flash);
 assert(call("b","detail",item)["item"]["ticket"]=="testInvite");call("c","detail",item,404);
 exec("UPDATE qx_flash_room SET state='closed'");assert(!call("b","detail",item)["item"].isMember("ticket"));
 J reply=item;reply["nonce"]="h-answer";reply["body"]="能帮到你";auto cid=call("b","comment",reply)["id"];
 J best=item;best["comment"]=cid;best["kind"]="best";call("b","thread",best,403);call("a","thread",best);
 best["kind"]="read";call("b","thread",best);
 auto thread=call("b","detail",item);assert(thread["marker"]=="1"&&thread["rows"][0]["floor"]==1&&thread["item"]["best"]==cid);
 best["kind"]="fine";best["on"]=true;call("b","thread",best,403);call("a","thread",best);
 req["channel"]="fine";assert(call("b","feed",req)["rows"].size()==1);
 auto dir=call("c","directory");for(auto &topic:dir["topics"])assert(topic["tag"]!="测试话题");
 manage["kind"]="mute";manage["hours"]=24;call("a","hub",manage);
 reply["nonce"]="muted";call("b","comment",reply,403);
 manage["kind"]="kick";call("a","hub",manage);call("b","detail",item,404);
 call("b","media",piece,404);
 J ops;ops["op"]="hubOps";ops["kind"]="freeze";ops["id"]=hid;ops["reason"]="test";
 call("admin","hubOps",ops);call("a","detail",item,404);
 ops["kind"]="approve";call("admin","hubOps",ops);
 J appeal=jo;appeal["kind"]="appeal";appeal["val"]="申诉";call("b","hub",appeal);
 J listing;listing["kind"]="appeal";assert(call("admin","list",listing)["rows"].size()==1);
 J listHub;listHub["kind"]="hubMembers";listHub["id"]=hid;assert(call("admin","list",listHub)["rows"].size()==1);
 J solve;solve["kind"]="resolve";solve["id"]=call("admin","list",listing)["rows"][0]["id"];solve["reason"]="已核实";
 call("admin","hubOps",solve);assert(call("b","inbox")["rows"][0]["message"]=="申诉处理结果 · 已核实");call("admin","hubOps",solve,409);
 J serial;serial["body"]="第一章";serial["format"]="连载";serial["category"]="游戏";serial["nonce"]="chapter1";serial["tags"].append("星际");
 J sub;sub["id"]=call("a","publish",serial)["id"];sub["kind"]="subscribe";sub["on"]=true;call("b","thread",sub);
 J chapter=sub;chapter["body"]="第二章";chapter["nonce"]="chapter2";call("a","comment",chapter);
 auto news=call("b","inbox");assert(news["rows"][0]["type"]=="连载更新");
 listing["kind"]="topics";assert(call("admin","list",listing)["rows"].size()>0);
 manage["kind"]="invite";call("a","hub",manage);jo["kind"]="join";call("b","hub",jo);
 ops["kind"]="mod";ops["on"]=true;ops["target"]="b";call("admin","hubOps",ops);

 jo["kind"]="members";assert(call("b","hub",jo)["hub"]["role"]=="mod");
 manage["kind"]="transfer";call("a","hub",manage);manage["kind"]="mod";call("a","hub",manage,403);
 std::cout<<"square OK\n";sqlite3_close(db);
}
CPP
c++ -std=c++17 -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/square.cpp" -ljsoncpp -lsqlite3 -o "$tmp/check"
"$tmp/check"
