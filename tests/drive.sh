#!/bin/sh
# Run the actual service in isolation against an in-memory SQL adapter.
# The SQLite harness checks rollback but cannot reproduce MySQL row locks.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp PointPosting.inl EncryptUtil.h Drive*.h LargeTransfer.h AccessPolicy.h MediaStorage.h "$tmp"
sed 's/media::storage()/media::fakeStorage()/g; /^#include <drogon/d; /^#include <jdbc/d' DriveService.cpp > "$tmp/drive.cpp"
cat > "$tmp/DatabaseConnectionPool.h" <<'CPP'
#include <sqlite3.h>
#include <memory>
#include <iostream>
#include <cassert>
#include <string>
#include <vector>
#include "MediaStorage.h"
using J=Json::Value;
using std::string;
static sqlite3* db;
static int64_t nowMs=100;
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
        if(q=="SELECT LAST_INSERT_ID()")q="SELECT last_insert_rowid()";
        if(q.find("INSERT INTO point_wallet")==0)q="INSERT OR IGNORE INTO point_wallet(owner_id) VALUES(?)";
        if(q.find("UNIX_TIMESTAMP")!=string::npos) q="SELECT "+std::to_string(nowMs);
        if(q.find("DELETE FROM qx_drive_share WHERE expires_ms")==0)q.resize(q.find(" LIMIT"));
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
    void rollback(){exec("ROLLBACK;BEGIN");}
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
}
namespace media {
Storage& fakeStorage(){
    static Storage t(std::filesystem::current_path(),[]{return std::vector<Disk>{{"C","C",std::filesystem::current_path(),true}};},[](const Path&){return reserve*2;});
    return t;
}
}

CPP
cat >>"$tmp/drive.cpp" <<'CPP'
int main(){
    std::ofstream("root.test") << transfer::hash("fixture");
    setenv("QX_DRIVE_KEY_FILE","root.test",1);
    sqlite3_open(":memory:",&db);
    exec(R"(
CREATE TABLE login(userAccount TEXT COLLATE NOCASE, id INTEGER, isBan INTEGER);
INSERT INTO login VALUES('a',1,0),('b',2,0),('c',3,0);
ALTER TABLE login ADD COLUMN sessionVersion INTEGER DEFAULT 1;
ALTER TABLE login ADD COLUMN password TEXT;
ALTER TABLE login ADD COLUMN salt TEXT DEFAULT 'salt';
CREATE TABLE qx_drive_migration(id INTEGER PRIMARY KEY,enabled INTEGER,failed_id TEXT,key_id TEXT);
INSERT INTO qx_drive_migration VALUES(1,1,'','');
CREATE TABLE qx_drive_pair(owner_name TEXT PRIMARY KEY,pair_id TEXT,public_key TEXT,envelope TEXT,expires_ms INTEGER,session_id TEXT);
CREATE TABLE qx_drive_vault(owner_name TEXT PRIMARY KEY,recovery TEXT,device_hash TEXT,proof_hash TEXT,created_ms INTEGER);
CREATE TABLE qx_drive_lock(owner_name TEXT PRIMARY KEY,pattern_salt TEXT,pattern_hash TEXT,failures INTEGER,grant_hash TEXT,expires_ms INTEGER);
CREATE TABLE qx_drive_product(sku INTEGER PRIMARY KEY,title TEXT UNIQUE,capacity_gb INTEGER,price INTEGER,listed INTEGER,revision INTEGER DEFAULT 1,changed_ms INTEGER);
CREATE TABLE qx_drive_order(entry_id INTEGER PRIMARY KEY,owner_id INTEGER,sku INTEGER,revision INTEGER,title TEXT,capacity_gb INTEGER,price INTEGER,before_gb INTEGER,created_ms INTEGER,UNIQUE(owner_id,before_gb));
CREATE TABLE point_wallet(owner_id INTEGER PRIMARY KEY,balance INTEGER DEFAULT 0);
CREATE TABLE point_entry(id INTEGER PRIMARY KEY,owner_id INTEGER,kind TEXT,delta INTEGER,balance_after INTEGER,gift_id INTEGER,request_key TEXT,note TEXT,created_ms INTEGER,UNIQUE(owner_id,request_key));
CREATE TABLE admin_event(at_ms INTEGER,kind TEXT,actor TEXT,account TEXT,reason TEXT);
CREATE TABLE friendrelation(fromUserId TEXT,toUserId TEXT,status INTEGER);
INSERT INTO friendrelation VALUES('a','b',1),('a','c',1);
CREATE TABLE userBlock(blockerUserName TEXT,blockedUserName TEXT);
CREATE TABLE groupChat(groupId INTEGER,isActive INTEGER);
CREATE TABLE groupMember(groupId INTEGER,userId TEXT,isQuit INTEGER);
INSERT INTO groupChat VALUES(42,1);
INSERT INTO groupMember VALUES(42,'a',0),(42,'c',0);
CREATE TABLE qx_drive(id TEXT PRIMARY KEY,owner_name TEXT,parent_id TEXT,title TEXT,object_id TEXT,digest TEXT,bytes_total INTEGER,state TEXT,starred INTEGER,request_id TEXT,created_ms INTEGER,touched_ms INTEGER,key_box TEXT,UNIQUE(owner_name,request_id));
CREATE TABLE qx_drive_share(token TEXT PRIMARY KEY,entry_id TEXT,sender TEXT,audience TEXT,target TEXT,can_copy INTEGER,expires_ms INTEGER,created_ms INTEGER);
)");
    using D=drive::Service;
    auto call=[](string user,string op,J q=J(),int code=100){
        q["op"]=op;
        try{auto x=D::handle(q,user);assert(code==100);return x;}
        catch(int c){assert(c==code);return J();}
    };
    media::fakeStorage().start();
    assert(access_policy::protectedRoute("/api/drive") && access_policy::protectedRoute("/api/drive/download"));
    {
        string object(32,'1');
        auto old=std::filesystem::path("driveData")/"11"/(object+".bin");
        std::filesystem::create_directories(old.parent_path());
        std::ofstream(old)<<"legacy";
        exec(("INSERT INTO qx_drive VALUES('"+object+"','b','','legacy','"+object+"','"+transfer::hash("legacy")+"',6,'ready',0,'seed',0,0,'')").c_str());
        D::migrate();
        drive::Access a;
        auto migrated=D::download("b",object,"","",&a);
        assert(migrated!=old&&drive::sealed::Reader(migrated,a.key,6).read(0,6)=="legacy");
        D::collect();assert(!std::filesystem::exists(old));
        exec("DELETE FROM qx_drive");
    }
    J q;
    q["name"]="trip";auto folder=call("a","folder",q)["item"]["id"];
    q["name"]="film.mp4";q["parent"]=folder;
    q["request"]=transfer::hash("job");q["digest"]=transfer::hash("video");q["size"]="5";q["offset"]="0";
    q["op"]="status";D::upload(q,"a","");
    assert(call("a","list")["used"].asInt64()==5);
    assert(call("A","list")["used"].asInt64()==5);
    J other=q;other["request"]=transfer::hash("second");
    try{D::upload(other,"a","");assert(false);}catch(int c){assert(c==409);}
    assert(call("a","list")["used"].asInt64()==5);
    J big=q;big["digest"]=transfer::hash("big content");big["size"]=std::to_string(drive::quota);big["request"]=transfer::hash("big");
    try{D::upload(big,"A","");assert(false);}catch(int c){assert(c==452);}
    q["op"]="append";D::upload(q,"a","video");D::upload(q,"a","video");
    q["op"]="finish";q["offset"]="5";
    auto item=D::upload(q,"a","")["item"];
    assert(item==D::upload(q,"a","")["item"]);
    auto id=item["id"].asString();
    assert(D::upload(other,"a","")["existing"].asBool());
    auto path=D::download("a",id,"");
    {
        drive::Access access;
        D::download("a",id,"","",&access);
        assert(std::filesystem::file_size(path)==33);
        assert(drive::sealed::Reader(path,access.key,5).read(1,3)=="ide");
        auto sample=drive::sealed::random(150002),key=drive::sealed::random(32);
        auto encoded=drive::sealed::encode(key,sample.size(),0,sample);
        std::ofstream("blocks",std::ios::binary)<<encoded;
        assert(drive::sealed::Reader("blocks",key,sample.size()).read(65232,72000)==sample.substr(65232,72000));
        encoded[56]^=1;std::ofstream("blocks",std::ios::binary)<<encoded;
        try{drive::sealed::Reader("blocks",key,sample.size()).read(0,1);assert(false);}catch(int e){assert(e==503);}
    }
    J ops;ops["ids"].append(id);ops["ids"].append("missing");ops["action"]="trash";
    call("a","batch",ops,404);
    assert(D::download("a",id,"")==path);
    ops["ids"].resize(1);call("a","batch",ops);
    ops["action"]="restore";call("a","batch",ops);
    assert(D::download("a",id,"")==path);
    try{D::download("b",id,"");assert(false);}catch(int c){assert(c==403);}
    J g;g["scope"]="friend";g["id"]=id;g["copy"]=false;g["target"]="b";g["days"]=7;
    call("b","share",g,403);
    J view;view["token"]=call("a","share",g)["token"];
    call("b","view",view);call("c","view",view,403);
    assert(D::download("b",id,view["token"].asString())==path);
    exec("INSERT INTO userBlock VALUES('b','a')");
    call("b","view",view,403);
    exec("DELETE FROM userBlock");
    call("b","save",view,403);
    assert(call("b","shares")["items"].size()==1);
    call("a","revoke",view);call("b","view",view,404);
    g["copy"]=true;g["scope"]="group";g["target"]="42";
    view["token"]=call("a","share",g)["token"];
    call("c","view",view);
    exec("UPDATE groupMember SET isQuit=1 WHERE userId='c'");
    call("c","view",view,403);call("c","save",view,403);
    exec("UPDATE groupMember SET isQuit=0");
    big.removeMember("parent");
    D::upload(big,"c","");
    assert(call("c","list")["used"].asInt64()==drive::quota);
    call("c","save",view,452);
    big["op"]="cancel";D::upload(big,"c","");D::collect();
    auto saved=call("c","save",view)["item"]["id"].asString();
    assert(call("c","save",view)["existing"].asBool());
    assert(call("c","list")["used"].asInt64()==5);
    nowMs+=8LL*86400000;
    call("c","view",view,403);
    J a;a["ids"].append(folder);a["action"]="move";a["parent"]=folder;
    call("a","batch",a,409);
    a["action"]="trash";call("a","batch",a,409);
    a["ids"][0]=id;call("b","batch",a,403);call("a","batch",a);
    assert(call("a","list")["used"].asInt64()==5);
    a["action"]="purge";call("a","batch",a);D::collect();
    assert(call("a","list")["used"].asInt64()==0);
    assert(D::download("c",saved,"")==path);
    a["ids"][0]=saved;a["action"]="trash";call("c","batch",a);
    nowMs+=31LL*86400000;D::collect();
    assert(!std::filesystem::exists(path));
    exec(("UPDATE login SET password='"+OpenSslEncryptUtil().sha256Encrypt("example","salt")+"'").c_str());
    {
        J auth;auth["op"]="vaultCreate";auth["password"]="example";auth["vault"]=transfer::hash("client");auth["recovery"]="wrapped";auth["masterProof"]=transfer::hash("proof");auth["device"]=transfer::hash("next");
        D::handle(auth,"a","","1");
        auto move=[&](string op){auth["op"]=op;return D::handle(auth,"a","","1");};
        auth["pair"]=transfer::hash("pair");auth["step"]="begin";move("vaultPair");
        auth["public"]=transfer::hash("pub");assert(D::pair(auth,"a")["packet"]=="");
        auth["step"]="approve";auth["packet"]="opaque";move("vaultPair");
        auth["ack"]=true;assert(D::pair(auth,"a")["packet"]=="opaque");
        try{D::pair(auth,"a");assert(false);}catch(int e){assert(e==410);}
        auth["op"]="vaultList";
        try{D::handle(auth,"a","","1");assert(false);}catch(int e){assert(e==403);}
        auth["vault"]=auth["device"];
        auto fileKey=drive::sealed::random(32);
        string blob=drive::sealed::encode(fileKey,5,0,"video");
        auth["request"]=transfer::hash("direct");auth["digest"]=transfer::hash(blob);
        auth["bytes"]=5;auth["box"]=string(96,'A');
        auto fileId=move("vaultBegin")["id"].asString();
        J put=auth;put["op"]="status";put["offset"]="0";put["size"]="33";put["name"]=fileId;
        D::upload(put,"a","");put["op"]="append";D::upload(put,"a",blob);
        put["op"]="finish";put["offset"]="33";D::upload(put,"a","");
        auto loc=D::download("a",fileId,"","",nullptr,auth["vault"].asString());
        assert(transfer::fileHash(loc)==transfer::hash(blob));
        assert(move("vaultList")["items"].size()==1);
        auth["id"]=fileId;auth["previous"]=auth["box"];
        move("vaultTrash");move("vaultRestore");move("vaultTrash");move("vaultPurge");D::collect();
        assert(!std::filesystem::exists(loc));
        q["request"]=transfer::hash("newjob");q["digest"]=transfer::hash("video");q["offset"]="0";q["op"]="status";
        auto vid=D::upload(q,"a","")["item"]["id"].asString();
        q["op"]="append";D::upload(q,"a","video");q["offset"]="5";q["op"]="finish";D::upload(q,"a","");
        auth["id"]=vid;
        auto meta=move("vaultKey");auth["version"]=meta["version"];auth["box"]=string(96,'A');
        move("vaultIn");assert(move("vaultList")["items"].size()==1);
        g["id"]=vid;call("a","share",g,403);
        try{D::download("a",vid,"");assert(false);}catch(int e){assert(e==403);}
        auth["previous"]=auth["box"];auth["name"]="trip";auth["key"]=meta["key"];auth["digest"]=meta["digest"];
        move("vaultOut");assert(move("vaultList")["items"].empty());
        exec(("DELETE FROM qx_drive WHERE id='"+vid+"'").c_str());
    }
    J l;l["op"]="lockSet";l["password"]="example";l["pattern"]="0258";
    try{D::handle(l,"a","","1");assert(false);}catch(int e){assert(e==400);}
    l["pattern"]="0125";
    assert(D::handle(l,"a","","1")["enabled"].asBool());
    call("a","list",J(),423);
    call("a","capacityShop",J(),423);
    call("a","capacityBuy",J(),423);
    // Star Shell Mall capacity endpoint stays readable without drive gesture unlock
    assert(call("a","mallCapacityShop")["extraGB"]==0);
    try{D::upload(q,"a","");assert(false);}catch(int e){assert(e==423);}
    try{D::download("a",string(32,'a'),"");assert(false);}catch(int e){assert(e==423);}
    l["op"]="lockVerify";
    auto grant=D::handle(l,"a","","1")["ticket"].asString();
    J list;list["op"]="list";
    assert(D::handle(list,"a",grant)["code"]==100);
    nowMs+=1800001;
    try{D::handle(list,"a",grant);assert(false);}catch(int e){assert(e==423);}
    l["pattern"]="0367";
    for(int i=1;i<=5;++i){
        auto r=D::handle(l,"a","","1");
        assert(r["remaining"]==5-i && r["code"]==(i==5?440:422));
    }
    try{D::handle(list,"a",grant);assert(false);}catch(int e){assert(e==423);}
    try{D::handle(l,"a","","1");assert(false);}catch(int e){assert(e==401);}
    l["op"]="lockSet";l["password"]="wrong";
    assert(D::handle(l,"a","","2")["code"]==422);
    l["password"]="example";assert(D::handle(l,"a","","2")["code"]==100);
    l["op"]="lockVerify";assert(D::handle(l,"a","","2")["code"]==100);
    l["op"]="lockDisable";assert(!D::handle(l,"a","","2")["enabled"].asBool());
    call("a","list");
    J offer;offer["op"]="save";offer["sku"]=0;offer["revision"]=0;
    offer["name"]="Extra";offer["gb"]=10;offer["price"]=120;offer["listed"]=true;
    try { D::manageProducts(offer,"");assert(false); }catch(int e){assert(e==403);}
    call("a","saveProduct",offer,400);
    auto first=D::manageProducts(offer,"admin")["products"][0];
    assert(first["sku"]==1 && first["revision"]==1);
    J buy;buy["op"]="capacityBuy";buy["sku"]=1;buy["revision"]=1;buy["beforeGB"]=0;
    buy["price"]=1;buy["gb"]=999;buy["request"]=transfer::hash("first purchase");
    auto reject=[&](int code){
        try { D::handle(buy,"a","","2");assert(false); } catch(int e){assert(e==code);}
    };
    reject(422);
    assert(call("a","list")["quota"].asInt64()==drive::quota);
    exec("INSERT INTO point_wallet VALUES(1,500)");
    exec("CREATE TRIGGER fail_order BEFORE INSERT ON qx_drive_order BEGIN SELECT RAISE(ABORT,'rollback test'); END");
    try{D::handle(buy,"a","","2");assert(false);}catch(const std::runtime_error&){}
    exec("DROP TRIGGER fail_order");
    assert(call("a","capacityShop")["balance"]==500);
    assert(call("a","capacityShop")["extraGB"]==0);
    auto result=D::handle(buy,"a","","2");
    assert(result["balance"]==380 && result["extraGB"]==10);
    assert(D::handle(buy,"a","","2")["balance"]==380);
    assert(call("a","list")["quota"].asInt64()==drive::quota*3);
    assert(call("b","list")["quota"].asInt64()==drive::quota);
    buy["request"]=transfer::hash("another purchase");reject(409);
    buy["beforeGB"]=10;
    offer["sku"]=1;offer["revision"]=1;offer["price"]=150;offer["gb"]=15;
    D::manageProducts(offer,"admin");reject(409);
    try{D::manageProducts(offer,"admin");assert(false);}catch(int e){assert(e==409);}
    buy["revision"]=2;
    result=D::handle(buy,"a","","2");
    assert(result["balance"]==230 && result["extraGB"]==25);
    // Star Shell Mall direct purchase works even without drive gesture ticket (still enforces sessionVersion)
    J mallBuy;mallBuy["op"]="mallCapacityBuy";mallBuy["sku"]=1;mallBuy["revision"]=2;mallBuy["beforeGB"]=25;
    mallBuy["request"]=transfer::hash("mall buy");
    try{D::handle(mallBuy,"a","","wrong_session");assert(false);}catch(int e){assert(e==401);}
    result=D::handle(mallBuy,"a","","2");
    assert(result["balance"]==80 && result["extraGB"]==40);
    offer["revision"]=2;offer["listed"]=false;
    D::manageProducts(offer,"admin");
    assert(call("a","capacityShop")["products"].empty());
    assert(call("a","mallCapacityShop")["products"].empty());
    buy["beforeGB"]=40;buy["request"]=transfer::hash("offline");reject(409);
    assert(call("a","list")["quota"].asInt64()==drive::quota*9);
    assert(call("a","capacityShop")["balance"]==80);
    exec("INSERT INTO qx_drive SELECT 'full', 'a','','file','f','digest',5368709120,'ready',0,'full',0,0,''");
    q["parent"]="";q["request"]=transfer::hash("extra upload");q["op"]="status";
    D::upload(q,"a","");
    std::cout<<"drive: OK\n";
}
CPP
${CXX:-c++} -std=c++17 -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/drive.cpp" EncryptUtil.cpp MediaStorage.cpp -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" -lcrypto -ljsoncpp -lsqlite3 -o "$tmp/check"
cd "$tmp"
./check
