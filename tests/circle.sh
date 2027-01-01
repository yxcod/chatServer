#!/bin/sh
# Run the actual service in isolation against an in-memory SQL adapter.
# SQLite does not reproduce MySQL row locks.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp CircleService.h "$tmp"
sed '/^#include <jdbc/d' CircleService.cpp > "$tmp/circle.cpp"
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
cat >> "$tmp/circle.cpp" <<'CPP'
int main(){
 sqlite3_open(":memory:",&db);
 exec(R"(
 CREATE TABLE qx_circle(id INTEGER PRIMARY KEY,gid INT,kind TEXT,ref_key TEXT,changed INT,payload TEXT,UNIQUE(gid,kind,ref_key));
 CREATE TABLE groupChat(groupId INT,isActive INT);
 INSERT INTO groupChat VALUES(1,1);
 CREATE TABLE groupMember(groupId INT,userId TEXT,role INT,isMuted INT,isQuit INT,groupNickName TEXT);
 INSERT INTO groupMember VALUES(1,'a',2,0,0,''),(1,'b',0,0,0,''),(1,'c',0,1,0,''),(1,'d',0,0,1,'');
 CREATE TABLE groupMessage(groupId INT,msgId INT,msgType INT,senderId TEXT,msgContent TEXT,sendTime INT,isDeleted INT);
 INSERT INTO groupMessage VALUES(1,10,1,'a','Hello',1699999999999,0),(2,11,2,'a','other',1,0),(1,12,2,'a','pic',2,0);
 CREATE TABLE login(id INT,userAccount TEXT,isBan INT);
 INSERT INTO login VALUES(1,'a',0),(2,'b',0);
 CREATE TABLE userinfo(userName TEXT,nickName TEXT);
 CREATE TABLE bh_player(owner_id INT,high_score INT);
 INSERT INTO bh_player VALUES(1,123);
 CREATE TABLE chatrecord(id INT,msgId INT,sendUserId TEXT,receiveId TEXT,sessionId TEXT);
 INSERT INTO chatrecord VALUES(9,30,'a','b','ab');
 CREATE TABLE friendrelation(fromUserId TEXT,toUserId TEXT,status INT);
 INSERT INTO friendrelation VALUES('a','b',1);
 CREATE TABLE private_chat_history_visibility(conversationId TEXT,userId TEXT,deletedThroughRecordId INT);
 CREATE TABLE userBlock(blockerUserName TEXT,blockedUserName TEXT);
 )");
 auto call=[](string who,string op,string data="{}",int code=100){
 auto v=circle::parse(data);v["op"]=op;if(!v.isMember("peer"))v["group"]=1;
 try{auto r=circle::CircleService::handle(v,who);assert(code==100);return r;}
 catch(int c){if(c!=code){std::cerr<<op<<" "<<data<<" "<<c<<"\n";abort();}return J();}
 };
 call("d","rank","{}",403);
 call("c","create","{}",403);
 string poll=R"({"token":"one","kind":"poll","multi":false,"anonymous":true,"options":["A","B"],"title":"test","minutes":5})";
 call("a","create",poll);
 assert(call("a","create",poll)["item"]["id"].asInt()==1);
 call("b","vote",R"({"id":1,"choices":[0,1]})",400);
 call("b","vote",R"({"id":1,"choices":[1]})");
 auto p=call("a","item",R"({"id":1})")["item"];
 assert(!p.isMember("votes") && p["counts"][1]==1 && p["total"]==1);
 call("b","close",R"({"id":1})",403);
 nowMs+=310000;
 call("b","vote",R"({"id":1,"choices":[0]})",409);
 call("a","create",R"({"kind":"chain","title":"go","minutes":10,"token":"x"})");
 for(int i=0;i<2;++i)assert(call("b","join",R"({"id":2,"note":"yes"})")["item"]["entries"].size()==1);
 assert(call("b","join",R"({"id":2,"note":""})")["item"]["entries"].empty());
 call("a","create",R"({"kind":"draw","token":"y","word":"cat","lines":[[0,100,200,400,300]]})");
 assert(!call("b","item",R"({"id":4})")["item"].isMember("word"));
 assert(call("b","guess",R"({"id":4,"guess":"cat"})")["item"]["winner"]=="b");
 call("a","create",R"({"kind":"dice","token":"z"})");
 call("a","create",R"({"kind":"truth","token":"t","mode":"真心话","options":["a","b"]})");
 call("a","create",R"({"kind":"wheel","token":"w","options":["a","b"]})");
 call("a","create",R"({"kind":"notice","token":"n","title":"Hi","body":"Hi","image":12})");
 auto n=call("a","remind",R"({"id":9})")["item"];assert(n["photo"]["body"]=="pic");
 assert(call("b","ack",R"({"id":9})")["item"]["ack"].asBool());
 assert(call("b","feed",R"({"kind":"draw"})")["items"].size()==1);
 auto gh=call("b","games","{}");
 assert(gh["stats"]["totalGames"].asInt()==4);
 assert(gh["stats"]["totalPlayers"].asInt()==5);
 assert(gh["items"].size()==4);
 for(auto &it:gh["items"]){
  string k=it["kind"].asString();
  assert(k=="dice"||k=="wheel"||k=="truth"||k=="draw");
  assert(it["at"].asInt64()>0 && it["players"].asInt()>=1);
 }
 auto ghDraw=call("b","games",R"({"filter":"draw"})");
 assert(ghDraw["items"].size()==1 && ghDraw["items"][0]["players"].asInt()==2 && ghDraw["items"][0]["winner"]=="b");
 auto rk=call("b","rank","{}");
 assert(rk["gameStats"]["totalGames"].asInt()==4 && rk["gameStats"]["totalPlayers"].asInt()==5);
 assert(call("b","search",R"({"q":"hello"})")["messages"].size()==1);
 assert(call("a","search",R"({"around":10})")["messages"].size()==2);
 call("b","mark",R"({"kind":"pin","id":10,"on":true})",403);
 call("a","mark",R"({"kind":"pin","id":11,"on":true})",404);
 call("a","mark",R"({"kind":"pin","id":10,"on":true})");
 call("b","react",R"({"ids":[10],"emoji":1,"on":true})");
 auto r=call("a","sync",R"({"ids":[10]})");assert(r["pin"].size()==1&&r["reactions"]["10"]["1"]["b"].asBool());
 call("b","react",R"({"ids":[10],"emoji":1,"on":false})");
 assert(call("a","sync",R"({"ids":[10]})")["reactions"].empty());
 call("a","mark",R"({"kind":"star","id":10,"on":true})");
 assert(call("b","marks")["star"].size()==1);
 exec("UPDATE groupMessage SET isDeleted=1 WHERE msgId=10");
 assert(call("b","marks")["star"].empty());
 call("a","react",R"({"peer":"b","ids":[30],"mine":true,"emoji":1,"on":true})");
 assert(call("b","sync",R"({"peer":"a","ids":[30]})")["reactions"].isMember("30p"));
 exec("INSERT INTO private_chat_history_visibility VALUES('ab','b',9)");
 assert(call("b","sync",R"({"peer":"a","ids":[30]})")["reactions"].empty());
 exec("INSERT INTO userBlock VALUES('a','b')");
 call("a","sync",R"({"peer":"b","ids":[30]})",403);
 call("b","sign");assert(call("b","sign")["sign"]["count"]==1);
 nowMs+=86400000;assert(call("b","sign")["sign"]["streak"]==2);
 // Custom templates for wheel and truth (create, list, update, permissions, delete)
 call("c","tpl_save",R"({"kind":"wheel","name":"禁言测试","options":["A","B"]})",403);
 call("b","tpl_save",R"({"kind":"wheel","name":"重复项","options":["A","A"]})",400);
 auto wt=call("b","tpl_save",R"({"kind":"wheel","name":"部门午饭","options":["酸菜鱼","湘菜","拉面"]})")["template"];
 assert(wt["name"]=="部门午饭" && wt["options"].size()==3 && wt["mine"].asBool() && wt["canDelete"].asBool());
 auto wtId=wt["id"].asInt64();
 auto tt=call("a","tpl_save",R"({"kind":"truth","mode":"真心话","name":"周五破冰","options":["最近开心事","想去哪里玩"]})")["template"];
 assert(tt["mode"]=="真心话" && tt["options"].size()==2);
 auto td=call("a","tpl_save",R"({"kind":"truth","mode":"大冒险","name":"聚会整活","options":["清唱五秒","发红包"]})")["template"];
 assert(td["mode"]=="大冒险");
 auto wList=call("a","tpl_list",R"({"kind":"wheel"})")["templates"];
 assert(wList.size()==1 && wList[0]["name"]=="部门午饭" && !wList[0]["mine"].asBool() && wList[0]["canDelete"].asBool());
 auto tAll=call("b","tpl_list",R"({"kind":"truth"})")["templates"];
 assert(tAll.size()==2);
 auto tOnly=call("b","tpl_list",R"({"kind":"truth","mode":"真心话"})")["templates"];
 assert(tOnly.size()==1 && tOnly[0]["name"]=="周五破冰");
 // Owner updates own wheel template; non-owner non-admin cannot delete admin's truth template
 auto wtUpd=call("b","tpl_save",string(R"({"id":)")+std::to_string(wtId)+R"(,"kind":"wheel","name":"部门聚餐","options":["火锅","烤肉"]})")["template"];
 assert(wtUpd["name"]=="部门聚餐" && wtUpd["options"].size()==2);
 call("b","tpl_del",string(R"({"id":)")+std::to_string(tt["id"].asInt64())+"}",403);
 assert(call("a","tpl_del",string(R"({"id":)")+std::to_string(wtId)+"}")["deleted"].asInt64()==wtId);
 assert(call("a","tpl_list",R"({"kind":"wheel"})")["templates"].empty());
 // Ensure templates do not pollute games history
 assert(call("b","games","{}")["stats"]["totalGames"].asInt()==4);
 std::cout<<"circle OK\n";
}
CPP
${CXX:-c++} -std=c++17 -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/circle.cpp" -ljsoncpp -lsqlite3 -o "$tmp/check"
"$tmp/check"
