#!/bin/sh
# Run the actual service in isolation against an in-memory SQL adapter.
# Real MySQL row locking, JPush delivery and device SDKs need integration testing.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp Plan*.h SystemNotice*.h MediaStorage.h "$tmp"
sed 's/media::storage()/media::fakeStorage()/g; /^#include "ChatManageController.h"/d; /^#include "JPushService.h"/d; /^#include <drogon/d; /^#include <jdbc/d' PlanService.cpp > "$tmp/plan.cpp"
cat > "$tmp/DatabaseConnectionPool.h" <<'CPP'
#include <sqlite3.h>
#include <memory>
#include <iostream>
#include <cassert>
#include <string>
#include <vector>
#include "SystemNoticeDao.h"
#include "MediaStorage.h"
using J=Json::Value;
using std::string;
static sqlite3* db;
static int nowMs=100;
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
namespace drogon::utils{
string getUuid(){static int i;return string(30,'a')+std::to_string(++i+10);}
string base64Decode(string s){return s;}
string base64Encode(string s){return s;}
}
#define LOG_WARN std::cerr
struct JPushService{template<class... T>static void pushToUsers(T... ){}};
struct ChatWSServer{template<class T>static void notifySystemNotices(T){}};
namespace media {
Storage& fakeStorage(){
    static Storage t(std::filesystem::current_path(),[]{return std::vector<Disk>{{"C","C",std::filesystem::current_path(),true}};},[](const Path&){return reserve*2;});
    return t;
}
}
static std::vector<string> events;
string notices::SystemNoticeDao::append(sql::Connection&,const notices::SystemNoticeModel& n){
    events.push_back(n.kind+n.owner);return n.owner;
}
CPP
cat >>"$tmp/plan.cpp" <<'CPP'
int main(){
    sqlite3_open(":memory:",&db);
    exec(R"(
CREATE TABLE login(userAccount TEXT, id INTEGER, isBan INTEGER);
INSERT INTO login VALUES('a',1,0),('b',2,0),('c',3,0);
CREATE TABLE friendrelation(fromUserId TEXT,toUserId TEXT,status INTEGER);
INSERT INTO friendrelation VALUES('a','b',1),('a','c',1);
CREATE TABLE userBlock(blockerUserName TEXT,blockedUserName TEXT);
CREATE TABLE groupChat(groupId INTEGER,isActive INTEGER);
CREATE TABLE groupMember(groupId INTEGER,userId TEXT,isQuit INTEGER);
INSERT INTO groupChat VALUES(42,1);
INSERT INTO groupMember VALUES(42,'a',0),(42,'c',0);
CREATE TABLE moment(authorUserName TEXT,content TEXT,status INTEGER,visibility INTEGER);
CREATE TABLE qx_plan(id INTEGER PRIMARY KEY,owner_name TEXT,request_id TEXT,version_no INTEGER DEFAULT 1,document TEXT,next_ms INTEGER);
CREATE TABLE qx_plan_member(plan_id INTEGER,account TEXT,state TEXT);
CREATE TABLE qx_plan_share(plan_id INTEGER,token TEXT,audience TEXT,target TEXT,options_json TEXT,frozen TEXT);
)");
    auto call=[](string actor,string op,J q=J(),int expected=100){
        q["op"]=op;q["id"]="1";
        try{auto result=plans::PlanService::handle(q,actor);assert(expected==100);return result;}
        catch(int status){assert(status==expected);return J();}
    };
    J create=plans::parse(R"({"title":"trip","invite":["b"],"request":"once","nodes":[
      {"title":"first","lead":10,"who":"*","place":"somewhere","lat":23,"lng":102,"detail":"private","due":700000},
      {"title":"second","who":"a","due":800000}]})");
    auto bad=create;bad["nodes"][1]["due"]=90;
    call("a","create",bad,422);
    assert(call("a","create",create)["id"]=="1");
    assert(call("a","create",create)["id"]=="1");
    assert(events.size()==1 && events.back()=="plan_invite2");
    assert(call("b","list")["plans"][0]["nodes"].empty());
    assert(call("b","get")["plan"]["pending"]==true);
    call("c","get",{},403);
    call("b","join");
    J link=plans::parse(R"({"scope":"friend","target":"c","version":2})");
    call("b","share",link,403);
    J view;view["token"]=call("a","share",link)["token"];
    call("b","view",view,403);
    auto item=call("c","view",view)["plan"];
    assert(!item.isMember("people")&&!item.isMember("owner"));
    for(auto k:{"detail","lat","lng","due","place","marks","assigned","who"})assert(!item["nodes"][0].isMember(k));
    link["snapshot"]=true;
    J snapshot;snapshot["token"]=call("a","share",link)["token"];
    nowMs=100001;
    plans::PlanService::tick();plans::PlanService::tick();
    assert(events.size()==3 && events.back()=="plan_soon2");
    J mark=plans::parse(R"({"index":1,"status":"done","version":2})");
    call("b","mark",mark,403);
    mark["index"]=0;
    call("b","mark",mark);
    call("a","mark",mark,409);
    assert(call("c","view",view)["plan"]["nodes"][0]["done"]==1);
    assert(call("c","view",snapshot)["plan"]["nodes"][0]["done"]==0);
    nowMs=900000;plans::PlanService::tick();plans::PlanService::tick();
    assert(events.size()==5 && events.back()=="plan_due1");
    auto ended=call("a","get")["plan"];
    assert(ended["ended"]==true && ended["nodes"][0]["status"]=="late");
    mark["version"]=3;
    call("a","mark",mark);
    assert(call("a","get")["plan"]["nodes"][0]["status"]=="done");
    call("a","revoke",view);call("c","view",view,404);
    link["scope"]="group";link["target"]="42";link["version"]=4;
    view["token"]=call("a","share",link)["token"];call("c","view",view);
    exec("UPDATE groupMember SET isQuit=1 WHERE userId='c'");
    call("c","view",view,403);
    link["scope"]="moment";link["target"]="";
    view["token"]=call("a","share",link)["token"];call("c","view",view,403);
    exec(("INSERT INTO moment VALUES('a','[计划导图] "+view["token"].asString()+"',0,1)").c_str());
    call("c","view",view);
    exec("UPDATE moment SET status=1");call("c","view",view,403);
    exec("INSERT INTO userBlock VALUES('c','a')");call("c","view",snapshot,403);
    exec("DELETE FROM userBlock");
    // The fixture substitutes only the transport codec, storing test bytes on a fake volume.
    mark["version"]=4;
    mark["photo"]=string("\xff\xd8\xff")+"test"+"\xff\xd9";
    call("a","mark",mark);
    auto photo=call("a","get")["plan"]["nodes"][0]["photos"][0];
    assert(photo.isString());
    J file;file["file"]=photo;
    assert(call("b","photo",file)["photo"]==mark["photo"]);
    call("c","photo",file,403);
    link["scope"]="friend";link["target"]="c";link["version"]=5;link["snapshot"]=false;
    file["token"]=call("a","share",link)["token"];call("c","image",file,403);
    link["photos"]=true;file["token"]=call("a","share",link)["token"];
    assert(call("c","image",file)["photo"]==mark["photo"]);
    mark.removeMember("photo");mark["removePhoto"]=true;mark["version"]=5;
    call("a","mark",mark);
    assert(call("a","get")["plan"]["nodes"][0]["photos"].empty());
    call("c","image",file,403);
    // A full pass requests early rescheduling. A partial pass returns to idle.
    for (int i=0; i<51; ++i)
        exec("INSERT INTO qx_plan(owner_name,request_id,document,next_ms) "
             "SELECT 'removed','batch',document,1 FROM qx_plan WHERE id=1");
    assert(plans::PlanService::tick());
    assert(!plans::PlanService::tick());
    assert(!plans::PlanService::tick());
    sqlite3_close(db);
    std::cout<<"plans: OK\n";
}
CPP
${CXX:-c++} -std=c++17 -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/plan.cpp" MediaStorage.cpp -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" -lcrypto -ljsoncpp -lsqlite3 -o "$tmp/check"
cd "$tmp"
./check
