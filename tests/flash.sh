#!/bin/sh
# Run the actual service in isolation against an in-memory SQL adapter.
# SQLite does not reproduce MySQL row locks.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp FlashService.h "$tmp"
sed '/^#include <jdbc/d' FlashService.cpp > "$tmp/flash.cpp"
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
cat >> "$tmp/flash.cpp" <<'CPP'
int main(){
 sqlite3_open(":memory:",&db);
 exec(R"(
 CREATE TABLE qx_flash_room(id INTEGER PRIMARY KEY AUTOINCREMENT,creator TEXT,state TEXT,created INT,expires INT,pin TEXT,meta TEXT);
 INSERT INTO sqlite_sequence VALUES('qx_flash_room',9999999);
 CREATE TABLE qx_flash_link(room INT, account TEXT,PRIMARY KEY(room,account));
 CREATE TABLE qx_flash_history(room INT,event_key TEXT,part INT,sent INT,packet TEXT,PRIMARY KEY(room,event_key,part));
 CREATE TABLE groupChat(groupId INTEGER PRIMARY KEY,groupName TEXT,groupAvatar TEXT,creatorId TEXT,description TEXT,maxMembers INT,isActive INT,createdAt INT,updatedAt INT);
 CREATE TABLE groupMember(groupId INT,userId TEXT,role INT,joinTime INT,quitTime INT,isQuit INT,groupNickName TEXT,isMuted INT,mutedBy TEXT,mutedAt INT);
 CREATE TABLE groupMessage(groupId INT,senderId TEXT,msgType INT,msgContent TEXT,extendInfo TEXT,fileSize INT,sendTime INT,isDeleted INT,isRead INT);
 CREATE TABLE groupConversations(groupId INT,updateTime INT,lastSenderId TEXT,lastMsg TEXT,validList TEXT,msgType INT);
 CREATE TABLE userinfo(userName TEXT,nickName TEXT,avatar TEXT);
 CREATE TABLE login(userAccount TEXT,isBan INT);
 CREATE TABLE friendrelation(fromUserId TEXT,toUserId TEXT,status INT);
 CREATE TABLE userBlock(blockerUserName TEXT,blockedUserName TEXT);
 INSERT INTO login VALUES('a',0),('b',0),('c',0),('d',0);
 INSERT INTO friendrelation VALUES('a','b',1),('c','a',1);
 )");
 using namespace flash;
 auto call=[](string actor,string op,J data,int code=100){
 data["op"]=op;try{auto v=Service::handle(data,actor);assert(code==100);return v;}
 catch(int e){if(e!=code)std::cerr<<actor<<" "<<op<<" got "<<e<<" expected "<<code<<"\n";assert(e==code);return J();}};
 auto count=[](string t){sql::Connection con;return one(con,"SELECT COUNT(*) FROM "+t);};
 J a;a["name"]="Trip";a["users"].append("b");a["users"].append("c");
 auto r=call("a","create",a)["room"];assert(r["state"]=="live" && r["members"].size()==3 && !r.isMember("key"));
 a["id"]=r["id"];a["part"]=0;a["nonce"]=string(32,'a');a["body"]="hello";a["kind"]="text";
 call("d","send",a,403);call("b","close",a,403);
 a["mention"]="d";call("a","send",a,400);a["mention"]="b";
 auto packet=call("a","send",a)["packet"];
 assert(parse(packet["raw"].asString())["mention"]=="b");
 assert(count("groupMessage")=="0" && count("qx_flash_history")=="0" && count("groupChat")=="0");
 J part=a;part["part"]=1;part["nonce"]=string(32,'e');part["data"]="QUJD";
 auto piece=call("b","send",part)["packet"];piece["id"]=r["id"];
 assert(count("qx_flash_history")=="0" && count("groupConversations")=="0" && count("qx_flash_room WHERE meta LIKE '%hello%' OR meta LIKE '%QUJD%'")=="0");
 packet["id"]=r["id"];
 call("b","import",packet,400);
 call("a","ask",a); call("a","promote",a,409);assert(count("groupChat")=="0");
 call("b","accept",a);call("a","promote",a);call("b","send",a,409);
 call("c","import",packet,403);call("b","import",packet);call("a","import",packet);
 assert(count("qx_flash_history")=="1");
 call("a","import",piece);call("b","import",piece);
 auto pieceRequest=part;pieceRequest["key"]=parse(piece["raw"].asString())["key"];
 assert(call("b","history",pieceRequest)["rows"][0]["data"]=="QUJD");
 call("d","history",pieceRequest,403);
 assert(count("qx_flash_history")=="2");
 packet["raw"]="forgery";call("a","import",packet,403);
 assert(call("b","history",a)["rows"][0]["body"]=="hello");
 call("c","accept",a);assert(count("groupMember")=="3");
 exec("UPDATE groupMember SET isQuit=1 WHERE userId='b'");
 call("b","history",a,403); call("b","status",a,403);call("b","import",piece,403);
 J near;near["pin"]="6257";near["lat"]=31.;near["lon"]=121.;
 auto first=call("a","create",near)["room"]["id"];
 near["lat"]=31.0013;
 auto second=call("b","create",near)["room"]["id"];
 assert(first!=second);
 near["lat"]=31.0008;
 assert(call("c","create",near)["room"]["id"]==second);
 near["lat"]=31.0002;
 assert(call("d","create",near)["room"]["id"]==first);
 J x;x["lat"]=31.;x["lon"]=121.;x["pin"]="0001";
 auto lobby=call("a","create",x)["room"];x["id"]=lobby["id"];
 assert(call("b","create",x)["room"]["id"]==x["id"]);
 x["lat"]=33.;assert(call("c","create",x)["room"]["id"]!=x["id"]);
 call("b","start",x,409);call("a","start",x);
 auto ticket=call("a","ticket",x);x["ticket"]=ticket["ticket"];call("c","join",x);
 x["user"]="c";call("a","kick",x);call("c","join",x,403);
 call("c","status",x);call("c","send",x,403);
 J normal;normal["name"]="Travel";normal["users"].append("b");
 auto third=call("a","create",normal)["room"];
 J q;q["id"]=third["id"];q["user"]="b";call("a","transfer",q);call("a","close",q,403);
 call("b","close",q);call("a","send",q,410);
 nowMs+=86400000;call("b","send",x,410);call("a","promote",x,410);Service::collect();
 assert(call("a","status",x)["room"]["state"]=="closed");
 std::cout<<"flash OK\n";
}
CPP
cat > "$tmp/ChatManageController.h" <<'CPP'
struct ChatWSServer {static void notifySparkEvent(const std::string&,const Json::Value&){}};
CPP
openssl_root=${OPENSSL_ROOT:-/opt/homebrew/opt/openssl@3}
${CXX:-c++} -std=c++17 -I/opt/homebrew/include -L/opt/homebrew/lib -I"$openssl_root/include" -L"$openssl_root/lib" "$tmp/flash.cpp" -ljsoncpp -lsqlite3 -lcrypto -o "$tmp/check"
"$tmp/check"
