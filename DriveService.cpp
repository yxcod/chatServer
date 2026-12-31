#include "DriveService.h"
#include "EncryptUtil.h"
#include <openssl/rand.h>
#include <openssl/evp.h>
#include "LargeTransfer.h"
#include "AccessPolicy.h"
#include "DatabaseConnectionPool.h"
#include "MediaStorage.h"
#include <drogon/utils/Utilities.h>
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <algorithm>
#include <vector>
#include <memory>
#include <set>
namespace drive {
namespace {
using std::string;
using Number=std::int64_t;
using V=Json::Value;
using Db = sql::Connection;
using Row = sql::ResultSet;
using Args = std::vector<string>;
using std::to_string;
auto prepare(Db& db, const string& query, const Args& args) {
    std::unique_ptr<sql::PreparedStatement> cmd(db.prepareStatement(query));
    unsigned i = 0;
    for (auto& a : args) cmd->setString(++i, a);
    return cmd;
}
template<class F> void read(Db& db, const string& query, const Args& args, F consume) {
    auto cmd = prepare(db,query,args);
    std::unique_ptr<Row> rows(cmd->executeQuery());
    while (rows->next()) consume(*rows);
}
string col(Row& r, int i) { return r.getString(i).asStdString(); }
string one(Db& db, const string& query, const Args& args = {}) {
    string value;
    read(db,query,args,[&](Row& r){ value=col(r,1); });
    return value;
}
int write(Db& db, const string& query, const Args& args) {
    return prepare(db,query,args)->executeUpdate();
}
Number clockMs(Db& db) {
    return std::stoll(one(db,"SELECT CAST(UNIX_TIMESTAMP(NOW(3))*1000 AS SIGNED)"));
}
void check(bool ok, int code=403) { if (!ok) throw code; }

string field(const V& v,const string& k,size_t limit,bool optional=false) {
    check(v.isObject(),400);
    if (optional && !v.isMember(k)) return "";
    check(v[k].isString(),400);
    auto s=v[k].asString();
    check(s.size()<=limit && s.find('\0')==string::npos &&
         (optional || s.find_first_not_of(" \r\n\t")!=string::npos),400);
    return s;
}
string uuid() {
    auto s=drogon::utils::getUuid();
    s.erase(std::remove(s.begin(),s.end(),'-'),s.end());
    std::transform(s.begin(),s.end(),s.begin(),[](char c){return c>='A'&&c<='F'?char(c+32):c;});
    return s;
}
bool friends(Db& db,const string& a,const string& b) {
    return !one(db,"SELECT 1 FROM friendrelation WHERE status=1 AND ((fromUserId=? AND toUserId=?) OR "
         "(fromUserId=? AND toUserId=?)) LIMIT 1",{a,b,b,a}).empty();
}
bool blocked(Db& db,const string& a,const string& b) {
    return !one(db,"SELECT 1 FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) OR "
         "(blockerUserName=? AND blockedUserName=?) LIMIT 1",{a,b,b,a}).empty();
}
bool inGroup(Db& db,const string& a,const string& g) {
    return !one(db,"SELECT 1 FROM groupMember m JOIN groupChat g ON m.groupId=g.groupId WHERE "
        "m.userId=? AND m.groupId=? AND m.isQuit=0 AND g.isActive=1",{a,g}).empty();
}
constexpr Number day=86400000;
using Entry=DriveModel;
using Share=DriveShareModel;
const string columns="id,owner_name,parent_id,title,object_id,digest,bytes_total,state,starred,request_id,created_ms,touched_ms";
const string grants="token,entry_id,sender,audience,target,can_copy,expires_ms,created_ms";
struct DriveDao {
    static std::vector<Entry> files(Db& db,const string& where,const Args& args) {
        std::vector<Entry> result;
        read(db,"SELECT "+columns+" FROM qx_drive WHERE "+where,args,[&](Row& r){
            result.push_back({col(r,1),col(r,2),col(r,3),col(r,4),col(r,5),col(r,6),
                r.getInt64(7),col(r,8),r.getInt64(9)!=0,col(r,10),r.getInt64(11),r.getInt64(12)});
        });
        return result;
    }
    static Entry get(Db& db,const string& id,bool lock=true) {
        auto rows=files(db,lock?"id=? FOR UPDATE":"id=?",{id});
        check(!rows.empty(),404);
        return rows.front();
    }
    static std::vector<Share> shares(Db& db,const string& where,const Args& args) {
        std::vector<Share> result;
        read(db,"SELECT "+grants+" FROM qx_drive_share WHERE "+where,args,[&](Row& r){
            result.push_back({col(r,1),col(r,2),col(r,3),col(r,4),col(r,5),
                r.getInt64(6)!=0,r.getInt64(7),r.getInt64(8)});
        });
        return result;
    }
    static void insert(Db& db,const Entry& f) {
        write(db,"INSERT INTO qx_drive("+columns+") VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
            {f.id,f.owner,f.parent,f.name,f.object,f.digest,to_string(f.bytes),f.state,
             "0",f.request,to_string(f.created),to_string(f.touched)});
    }
};
string ownerName(Db& db,const string& actor,bool lock) {
    // First read in every quota-changing transaction. The first consistent
    // read must happen AFTER acquiring the account lock (InnoDB RR).
    // The account table can use a case-insensitive collation. Always key
    // binary drive records by the stored account, never a spelling variant.
    check(!actor.empty());
    auto name=one(db,lock?"SELECT userAccount FROM login WHERE userAccount=? AND isBan=0 FOR UPDATE":
                          "SELECT userAccount FROM login WHERE userAccount=? AND isBan=0",{actor});
    check(!name.empty());
    return name;
}
void uniqueName(Db& db,const Entry& f,const string& parent,const string& name){
    if(!f.object.empty())return;
    check(one(db,"SELECT 1 FROM qx_drive WHERE owner_name=? AND parent_id=? AND title=? AND object_id='' AND state='ready' AND id<>?",
        {f.owner,parent,name,f.id}).empty(),409);
}
Number usage(Db& db,const string& actor) {
    return std::stoll(one(db,"SELECT COALESCE(SUM(bytes_total),0) FROM qx_drive WHERE owner_name=? AND state<>'purging'",{actor}));
}
constexpr Number gib=1024LL*1024*1024;
constexpr Number maxExtra=10240;

struct CapacityDao {
    static Number extra(Db& db,const string& actor) {
        return std::stoll(one(db,"SELECT COALESCE(SUM(capacity_gb),0) FROM qx_drive_order "
            "WHERE owner_id=(SELECT id FROM login WHERE userAccount=?)",{actor}));
    }
    static std::vector<DriveProductModel> products(Db& db,bool admin,Number sku=0) {
        std::vector<DriveProductModel> result;
        const string query="SELECT sku,title,capacity_gb,price,listed,revision,changed_ms FROM qx_drive_product ";
        read(db,query+(sku?"WHERE sku=? FOR UPDATE":admin?"ORDER BY sku DESC":"WHERE listed=1 ORDER BY capacity_gb,price,sku"),
             sku?Args{to_string(sku)}:Args{},[&](Row& r){
            result.push_back({r.getInt64(1),col(r,2),r.getInt64(3),r.getInt64(4),
                              r.getInt64(5)!=0,r.getInt64(6),r.getInt64(7)});
        });
        return result;
    }
    static void save(Db& db,DriveProductModel& p,const string& admin) {
        Args args{p.title,to_string(p.gb),to_string(p.price),p.listed?"1":"0",to_string(p.changed)};
        check(one(db,"SELECT 1 FROM qx_drive_product WHERE title=? AND sku<>?",{p.title,to_string(p.sku)}).empty(),409);
        if(p.sku){
            args.push_back(to_string(p.sku));args.push_back(to_string(p.revision));
            check(write(db,"UPDATE qx_drive_product SET title=?,capacity_gb=?,price=?,listed=?,changed_ms=?,"
                "revision=revision+1 WHERE sku=? AND revision=?",args)==1,409);
        }else{
            check(write(db,"INSERT INTO qx_drive_product(title,capacity_gb,price,listed,changed_ms) VALUES(?,?,?,?,?)",args)==1,500);
            p.sku=std::stoll(one(db,"SELECT LAST_INSERT_ID()"));
        }
        check(write(db,"INSERT INTO admin_event(at_ms,kind,actor,account,reason) VALUES(?,?,?,?,?)",
            {to_string(p.changed),"driveProduct",admin,"",to_string(p.sku)+" "+p.title+" +"+to_string(p.gb)+
             "GB / "+to_string(p.price)+(p.listed?" ON":" OFF")})==1,500);
    }
    static void order(Db& db,const DriveOrderModel& o) {
        check(write(db,"INSERT INTO qx_drive_order(entry_id,owner_id,sku,revision,title,capacity_gb,price,before_gb,created_ms) "
             "VALUES(?,?,?,?,?,?,?,?,?)",{o.entry,o.owner,to_string(o.sku),to_string(o.revision),o.title,
             to_string(o.gb),to_string(o.price),to_string(o.before),to_string(o.created)})==1,500);
    }
};

V catalog(Db& db,bool admin) {
    V out;out["code"]=100;out["products"]=V(Json::arrayValue);
    for(const auto& p:CapacityDao::products(db,admin)){
        V row;row["sku"]=Json::Int64(p.sku);row["name"]=p.title;row["gb"]=Json::Int64(p.gb);
        row["price"]=Json::Int64(p.price);row["listed"]=p.listed;
        row["revision"]=Json::Int64(p.revision);row["changed"]=Json::Int64(p.changed);
        out["products"].append(row);
    }
    return out;
}
Number integer(const V& b,const char* key,Number low,Number high){
    const auto& n=b[key];
    check(n.isIntegral() && n.isInt64() && n.asInt64()>=low && n.asInt64()<=high,400);
    return n.asInt64();
}

#include "PointPosting.inl"

// The caller holds the canonical account lock. Price and size always come
// from the locked product. A retry after a lost response returns current state.
V capacityShop(Db& db,const V& b,const string& actor,bool buy,Number now){
    const auto owner=one(db,"SELECT id FROM login WHERE userAccount=?",{actor});
    check(!owner.empty());
    auto extra=CapacityDao::extra(db,actor);
    if(buy){
        const auto sku=integer(b,"sku",1,4294967295LL);
        const auto revision=integer(b,"revision",1,4294967295LL);
        const auto before=integer(b,"beforeGB",0,maxExtra);
        const auto key=field(b,"request",64);
        check(transfer::digestValid(key),400);
        const auto request="drive:"+key;
        const auto entry=one(db,"SELECT id FROM point_entry WHERE owner_id=? AND request_key=?",{owner,request});
        if(!entry.empty()){
            check(!one(db,"SELECT 1 FROM qx_drive_order WHERE entry_id=? AND owner_id=? AND sku=? AND revision=? AND before_gb=?",
                 {entry,owner,to_string(sku),to_string(revision),to_string(before)}).empty(),409);
        }else{
            check(extra==before,409);
            auto products=CapacityDao::products(db,false,sku);
            check(products.size()==1,409);
            const auto& p=products.front();
            check(p.listed && p.revision==revision,409);
            check(p.price>=1 && p.price<=1000000 && p.gb>=1 && p.gb<=1024,400);
            check(extra+p.gb<=maxExtra,454);
            post(db,owner,"deduct",-static_cast<int>(p.price),"",request,
                 u8"私人云盘扩容 +"+to_string(p.gb)+" GB · "+p.title,now);
            CapacityDao::order(db,{one(db,"SELECT LAST_INSERT_ID()"),owner,p.sku,p.revision,p.title,p.gb,p.price,extra,now});
            extra+=p.gb;
        }
    }
    V out=catalog(db,false);
    const auto balance=one(db,"SELECT balance FROM point_wallet WHERE owner_id=?",{owner});
    out["balance"]=Json::Int64(balance.empty()?0:std::stoll(balance));
    out["extraGB"]=Json::Int64(extra);
    out["maxExtraGB"]=Json::Int64(maxExtra);
    out["quota"]=Json::Int64(quota+extra*gib);
    return out;
}

void reserve(Db& db,const string& actor,Number size) {
    check(size<=quota+CapacityDao::extra(db,actor)*gib-usage(db,actor),452);
    check(std::stoll(one(db,"SELECT COUNT(*) FROM qx_drive WHERE owner_name=?",{actor}))<20000,453);
}
void parentOK(Db& db,const string& actor,string parent,const string& exclude={}) {
    std::set<string> seen;
    while(!parent.empty()) {
        check(parent!=exclude && seen.insert(parent).second,409);
        auto d=DriveDao::get(db,parent,false);
        check(d.owner==actor && d.object.empty() && d.state=="ready");
        parent=d.parent;
    }
}
string title(const V& b) {
    auto name=field(b,"name",180);
    check(access_policy::safeSegment(name)&&name!="."&&name!="..",400);
    return name;
}
media::Path relative(const Entry& f) {
    return media::Path("driveData")/f.object.substr(0,2)/(f.object+".bin");
}
V info(const Entry& f) {
    V v;
    v["id"]=f.id;v["name"]=f.name;v["folder"]=f.object.empty();
    v["parent"]=f.parent;v["bytes"]=Json::Int64(f.bytes);v["state"]=f.state;
    v["star"]=f.star;v["created"]=Json::Int64(f.created);v["changed"]=Json::Int64(f.touched);
    v["digest"]=f.digest;
    return v;
}
bool permits(Db& db,const Share& g,const string& actor) {
    if (actor==g.sender) return true;
    if (blocked(db,g.sender,actor) || one(db,"SELECT 1 FROM login WHERE userAccount=? AND isBan=0",{g.sender}).empty()) return false;
    if (g.scope=="friend") return g.target==actor && friends(db,actor,g.sender);
    return g.scope=="group" && inGroup(db,actor,g.target) && inGroup(db,g.sender,g.target);
}
Entry resolve(Db& db,const string& actor,const string& id,const string& token,Share& g,bool copy=false) {
    if (!token.empty()) {
        auto links=DriveDao::shares(db,copy?"token=? FOR UPDATE":"token=?",{token});
        check(!links.empty(),404);
        g=links.front();
        check((!g.expires||g.expires>clockMs(db)) && permits(db,g,actor),403);
        check(!copy||(g.copy && actor!=g.sender));
        check(id.empty()||id==g.entry);
    }
    auto f=DriveDao::get(db,token.empty()?id:g.entry,copy);
    check(f.state=="ready"&&!f.object.empty()&&f.owner==(token.empty()?actor:g.sender));
    return f;
}
V describe(const Share& g) {
    V v;
    v["token"]=g.token;v["target"]=g.target;v["owner"]=g.sender;v["scope"]=g.scope;
    v["copy"]=g.copy;v["expires"]=Json::Int64(g.expires);v["created"]=Json::Int64(g.created);
    return v;
}
struct LockDao {
    static DriveLockModel load(Db& db,const string& owner) {
        DriveLockModel lock{owner,"","",0,"",0};
        read(db,"SELECT pattern_salt,pattern_hash,failures,grant_hash,expires_ms "
             "FROM qx_drive_lock WHERE owner_name=?",{owner},[&](Row& row){
            lock.salt=col(row,1); lock.hash=col(row,2);
            lock.failures=row.getInt64(3); lock.grant=col(row,4); lock.expires=row.getInt64(5);
        });
        return lock;
    }
    // Caller holds the canonical login row FOR UPDATE, including first setup.
    static void store(Db& db,const DriveLockModel& lock) {
        write(db,"DELETE FROM qx_drive_lock WHERE owner_name=?",{lock.owner});
        if(!lock.hash.empty() || lock.failures)
            write(db,"INSERT INTO qx_drive_lock(owner_name,pattern_salt,pattern_hash,failures,grant_hash,expires_ms) "
                  "VALUES(?,?,?,?,?,?)",{lock.owner,lock.salt,lock.hash,to_string(lock.failures),lock.grant,to_string(lock.expires)});
    }
};
string randomHex() {
    unsigned char bytes[16];
    check(RAND_bytes(bytes,sizeof bytes)==1,503);
    return transfer::hash(std::string_view(reinterpret_cast<const char*>(bytes),sizeof bytes)).substr(0,32);
}
string patternHash(const string& pattern,const string& salt) {
    unsigned char key[32];
    check(PKCS5_PBKDF2_HMAC(pattern.data(),static_cast<int>(pattern.size()),
        reinterpret_cast<const unsigned char*>(salt.data()),static_cast<int>(salt.size()),
        600000,EVP_sha256(),sizeof key,key)==1,503);
    return transfer::hash(std::string_view(reinterpret_cast<const char*>(key),sizeof key));
}
bool sameDigest(const string& a,const string& b) {
    return a.size()==64 && b.size()==64 && CRYPTO_memcmp(a.data(),b.data(),64)==0;
}
bool validPattern(const string& p) {
    if(p.size()<4 || p.size()>9) return false;
    bool used[9]={};
    int prev=-1;
    for(char c:p){
        const int i=c-'0';
        if(i<0 || i>8 || used[i]) return false;
        if(prev>=0 && (prev/3+i/3)%2==0 && (prev%3+i%3)%2==0 && !used[(prev+i)/2]) return false;
        used[i]=true; prev=i;
    }
    return true;
}
void requireGrant(Db& db,const string& actor,const string& ticket) {
    const auto lock=LockDao::load(db,actor);
    if(lock.hash.empty()) return;
    check(ticket.size()==32 && lock.expires>clockMs(db) && sameDigest(lock.grant,transfer::hash(ticket+one(db,"SELECT sessionVersion FROM login WHERE userAccount=?",{actor}))),423);
}

V lockAction(Db& db,const string& actor,const string& op,const V& b,const string& session,Number now) {
    auto lock=LockDao::load(db,actor);
    V out; out["code"]=100; out["enabled"]=!lock.hash.empty();
    out["remaining"]=Json::Int64(5-lock.failures);
    if(op=="lockStatus") return out;
    // Recheck after taking the account lock: a queued request cannot use a revoked session.
    check(!session.empty() && session==one(db,"SELECT sessionVersion FROM login WHERE userAccount=?",{actor}),401);
    bool ok=false;
    if(op=="lockVerify"){
        check(!lock.hash.empty(),409);
        auto p=field(b,"pattern",9);
        check(validPattern(p),400);
        ok=sameDigest(lock.hash,patternHash(p,lock.salt));
        if(ok){
            auto ticket=randomHex();
            lock.grant=transfer::hash(ticket+session);
            lock.expires=now+30*60*1000;
            out["ticket"]=ticket;
        }
    } else {
        check(op=="lockSet" || op=="lockDisable",400);
        const auto password=field(b,"password",1024);
        read(db,"SELECT password,salt FROM login WHERE userAccount=?",{actor},[&](Row& row){
            ok=sameDigest(OpenSslEncryptUtil().sha256Encrypt(password,col(row,2)),col(row,1));
        });
        if(ok){
            lock={actor,"","",0,"",0};
            if(op=="lockSet"){
                auto p=field(b,"pattern",9);
                check(validPattern(p),400);
                lock.salt=randomHex();
                lock.hash=patternHash(p,lock.salt);
            }
            out["enabled"]=!lock.hash.empty();
        }
    }
    if(ok) lock.failures=0;
    else {
        out["code"]=422;
        if(++lock.failures>=5){
            check(write(db,"UPDATE login SET sessionVersion=sessionVersion+1 WHERE userAccount=? AND sessionVersion=?",
                        {actor,session})==1,401);
            lock.failures=0; lock.grant.clear(); lock.expires=0;
            out["code"]=440;
        }
    }
    LockDao::store(db,lock);
    out["remaining"]=Json::Int64(out["code"].asInt()==440?0:5-lock.failures);
    return out;
}

V run(Db& db,const V& b,const string& principal,const string& ticket,const string& session) {
    auto op=field(b,"op",20),id=field(b,"id",32,true),parent=field(b,"parent",32,true);
    auto actor=ownerName(db,principal,op!="list"&&op!="view"&&op!="shares");
    auto now=clockMs(db);
    if(op.rfind("lock",0)==0) return lockAction(db,actor,op,b,session,now);
    if(op!="view") requireGrant(db,actor,ticket);
    V out;out["code"]=100;
    if(op=="capacityBuy" || op=="capacityShop"){
        if(op=="capacityBuy") check(!session.empty() && session==one(db,
            "SELECT sessionVersion FROM login WHERE userAccount=?",{actor}),401);
        return capacityShop(db,b,actor,op=="capacityBuy",now);
    }
    if(op=="list") {
        out["quota"]=Json::Int64(quota+CapacityDao::extra(db,actor)*gib);out["used"]=Json::Int64(usage(db,actor));
        auto& a=out["items"];a=V(Json::arrayValue);
        auto rows=DriveDao::files(db,"owner_name=? AND state<>'purging' AND id>? ORDER BY id LIMIT 301",
            {actor,field(b,"after",32,true)});
        for(auto& f:rows) {
            if(a.size()>=300){out["after"]=rows[299].id;break;}
            a.append(info(f));
        }
        return out;
    }
    if(op=="folder") {
        parentOK(db,actor,parent);
        auto name=title(b);
        check(one(db,"SELECT 1 FROM qx_drive WHERE owner_name=? AND parent_id=? AND title=? AND object_id='' AND state='ready'",{actor,parent,name}).empty(),409);
        reserve(db,actor,0);
        Entry d{uuid(),actor,parent,name,"","",0,"ready",false,uuid(),now,now};
        DriveDao::insert(db,d);out["item"]=info(d);return out;
    }
    if(op=="shares") {
        auto& a=out["items"];a=V(Json::arrayValue);
        const bool sent=b["sent"]==true;
        string where=sent?"sender=?":"sender<>? AND ((audience='friend' AND target=?) OR (audience='group' AND target IN (SELECT CAST(groupId AS CHAR) FROM groupMember WHERE userId=? AND isQuit=0)))";
        Args args=sent?Args{actor}:Args{actor,actor,actor};
        args.push_back(to_string(now));
        auto cursor=field(b,"after",32,true);
        if(!cursor.empty())args.push_back(cursor);
        auto rows=DriveDao::shares(db,"("+where+")"+
            " AND (expires_ms=0 OR expires_ms>?)"+(cursor.empty()?"":" AND token>?")+" ORDER BY token LIMIT 61",args);
        for(size_t i=0;i<rows.size();++i) {
            if(i==60){out["after"]=rows[59].token;break;}
            auto& g=rows[i];
            if (!permits(db,g,actor)) continue;
            auto f=DriveDao::get(db,g.entry,false);
            if(f.state!="ready")continue;
            V v=describe(g);v["item"]=info(f);a.append(v);
        }
        return out;
    }
    if(op=="revoke") {
        write(db,"DELETE FROM qx_drive_share WHERE sender=? AND token=?",{actor,field(b,"token",32)});
        return out;
    }
    if(op=="view"||op=="save") {
        Share g;
        auto f=resolve(db,actor,id,field(b,"token",32),g,op=="save");
        if(op=="view" && g.sender==actor) requireGrant(db,actor,ticket);
        if(op=="view"){out["share"]=describe(g);out["item"]=info(f);return out;}
        parentOK(db,actor,parent);
        auto prior=DriveDao::files(db,"owner_name=? AND digest=? AND state='ready' LIMIT 1",{actor,f.digest});
        if(!prior.empty()){out["item"]=info(prior.front());out["existing"]=true;return out;}
        reserve(db,actor,f.bytes);
        f.owner=actor;f.id=uuid();f.parent=parent;f.star=false;f.created=f.touched=now;
        f.request=uuid();
        DriveDao::insert(db,f);out["item"]=info(f);return out;
    }
    if(op=="batch") {
        check(b["ids"].isArray()&&b["ids"].size()&&b["ids"].size()<=100,400);
        auto action=field(b,"action",16);
        for(auto& key:b["ids"]) {
            check(key.isString(),400);
            auto f=DriveDao::get(db,key.asString());
            check(f.owner==actor);
            if(action=="restore"||action=="purge") {
                check(f.state=="trash",409);
                if(action=="purge")write(db,"UPDATE qx_drive SET state='purging',touched_ms=? WHERE id=?",{to_string(now),f.id});
                else {
                    check(f.touched+30*day>now,410);
                    uniqueName(db,f,f.parent,f.name);
                    write(db,"UPDATE qx_drive SET state='ready',touched_ms=? WHERE id=?",{to_string(now),f.id});
                }
                continue;
            }
            if(action=="cancel"){
                check(f.state=="pending",409);
                write(db,"UPDATE qx_drive SET state='purging',touched_ms=? WHERE id=?",{to_string(now),f.id});
                continue;
            }
            check(f.state=="ready",409);
            if(action=="trash") {
                if(f.object.empty())check(one(db,"SELECT 1 FROM qx_drive WHERE parent_id=? AND state<>'purging' LIMIT 1",{f.id}).empty(),409);
                write(db,"DELETE FROM qx_drive_share WHERE entry_id=?",{f.id});
                write(db,"UPDATE qx_drive SET state='trash',touched_ms=? WHERE id=?",{to_string(now),f.id});
            } else if(action=="move") {
                parentOK(db,actor,parent,f.id);
                uniqueName(db,f,parent,f.name);
                write(db,"UPDATE qx_drive SET parent_id=? WHERE id=?",{parent,f.id});
            } else if(action=="star") {
                check(b["value"].isBool(),400);
                write(db,"UPDATE qx_drive SET starred=? WHERE id=?",{b["value"].asBool()?"1":"0",f.id});
            } else if(action=="rename") {
                check(b["ids"].size()==1,400);
                uniqueName(db,f,f.parent,title(b));
                write(db,"UPDATE qx_drive SET title=? WHERE id=?",{title(b),f.id});
            } else throw 400;
        }
        return out;
    }
    if(op=="share") {
        auto f=DriveDao::get(db,id);
        check(f.owner==actor && f.state=="ready" && !f.object.empty());
        auto target=field(b,"target",64),scope=field(b,"scope",8);
        check(b["days"].isInt()&&b["copy"].isBool(),400);
        int days=b["days"].asInt();
        check(days==0||days==1||days==7||days==30,400);
        if(scope=="friend")target=ownerName(db,target,false);
        check(scope=="friend" ? actor!=target&&friends(db,actor,target)&&!blocked(db,actor,target) :
            scope=="group"&&access_policy::groupNumber(target)&&inGroup(db,actor,target));
        check(std::stoll(one(db,"SELECT COUNT(*) FROM qx_drive_share WHERE sender=?",{actor}))<2000,429);
        auto token=uuid();
        write(db,"INSERT INTO qx_drive_share("+grants+") VALUES(?,?,?,?,?,?,?,?)",
            {token,id,actor,scope,target,b["copy"].asBool()?"1":"0",to_string(days?now+days*day:0),to_string(now)});
        out["token"]=token;return out;
    }
    throw 400;
}
}
Json::Value Service::manageProducts(const V& b,const string& admin) {
    check(!admin.empty());
    auto op=field(b,"op",16);
    check(op=="list" || op=="save",400);
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    if(op=="save"){
        auto name=field(b,"name",64);
        check(name.find_first_of("\r\n\t")==string::npos && name.front()!=' ' && name.back()!=' ' && b["listed"].isBool(),400);
        DriveProductModel p{integer(b,"sku",0,4294967295LL),name,integer(b,"gb",1,1024),
             integer(b,"price",1,1000000),b["listed"].asBool(),integer(b,"revision",0,4294967295LL),clockMs(*db)};
        check((p.sku==0)==(p.revision==0),400);
        CapacityDao::save(*db,p,admin);
    }
    auto out=catalog(*db,true);
    db->commit();
    return out;
}

Json::Value Service::handle(const V& b,const string& actor,const string& ticket,const string& session) {
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    auto result=run(*db,b,actor,ticket,session);
    db->commit();return result;
}
media::Path Service::download(const string& actor,const string& id,const string& token,const string& ticket) {
    check(!actor.empty()&&!id.empty()&&id.size()==32&&token.size()<=32);
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Share g;
    auto owner=ownerName(*db,actor,false);
    if(token.empty()) requireGrant(*db,owner,ticket);
    auto f=resolve(*db,owner,id,token,g);
    if(!token.empty() && g.sender==owner) requireGrant(*db,owner,ticket);
    db->commit();
    auto path=media::storage().find(relative(f));
    check(!path.empty() && std::filesystem::file_size(path)==static_cast<media::Bytes>(f.bytes),503);
    return path;
}
Json::Value Service::upload(const V& b,const string& principal,std::string_view data,const string& ticket) {
    const auto op=field(b,"op",10),request=field(b,"request",64),digest=field(b,"digest",64);
    const auto name=title(b),parent=field(b,"parent",32,true);
    transfer::Size size=0,offset=0;
    check(!principal.empty()&&transfer::digestValid(request)&&transfer::digestValid(digest)&&
        transfer::number(field(b,"size",16),size)&&size&&size<=quota&&
        transfer::number(field(b,"offset",16),offset)&&offset<=size,400);
    using A=media::Upload::Action;
    check(op=="status"||op=="append"||op=="finish"||op=="cancel",400);
    check(op=="append"?(!data.empty()&&data.size()<=transfer::chunk):data.empty(),400);
    check(op!="finish"||offset==size,400);
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    auto actor=ownerName(*db,principal,op=="status");
    requireGrant(*db,actor,ticket);
    auto rows=DriveDao::files(*db,"owner_name=? AND request_id=? FOR UPDATE",{actor,request});
    const auto now=clockMs(*db);
    V out;out["code"]=100;out["sha256"]=digest;
    if(rows.empty()) {
        check(op=="status",409);
        parentOK(*db,actor,parent);
        auto existing=DriveDao::files(*db,"owner_name=? AND digest=? AND state='ready' LIMIT 1",{actor,digest});
        if(!existing.empty()) {
            check(existing.front().bytes==static_cast<Number>(size),409);
            out["existing"]=true;out["complete"]=true;out["offset"]=Json::UInt64(size);
            out["item"]=info(existing.front()); db->commit();return out;
        }
        check(one(*db,"SELECT 1 FROM qx_drive WHERE owner_name=? AND digest=? AND state='pending' LIMIT 1",{actor,digest}).empty(),409);
        reserve(*db,actor,size);
        auto id=uuid();
        rows.push_back({id,actor,parent,name,id,digest,static_cast<Number>(size),"pending",false,request,now,now});
        DriveDao::insert(*db,rows.front());
    }
    auto f=rows.front();
    check(f.digest==digest&&f.bytes==static_cast<Number>(size),409);
    if(f.state=="ready") {
        out["complete"]=true;out["offset"]=Json::UInt64(size);out["item"]=info(f);
        db->commit();return out;
    }
    check(f.state=="pending"&&f.parent==parent&&f.name==name,409);
    auto action=op=="status"?A::status:op=="cancel"?A::cancel:op=="finish"?A::finish:A::append;
    auto receipt=media::storage().transfer({relative(f),transfer::hash("drive:"+f.id),digest,size,offset,action,data,false});
    check(receipt.code==100,receipt.code);
    const bool ready=!receipt.file.empty();
    f.state=ready?"ready":op=="cancel"?"purging":"pending";
    if(f.state!="pending"||now-f.touched>60000)
        write(*db,"UPDATE qx_drive SET state=?,touched_ms=? WHERE id=?",{f.state,to_string(now),f.id});
    db->commit();
    out["offset"]=Json::UInt64(receipt.offset);out["complete"]=ready;
    out["item"]=info(f);
    return out;
}
void Service::collect() {
    for(int n=0;n<64;++n) {
        auto db=DatabaseConnectionPool::instance().acquire();
        db->setAutoCommit(false);
        const auto now=clockMs(*db);
        if(!n)write(*db,"DELETE FROM qx_drive_share WHERE expires_ms>0 AND expires_ms<=? LIMIT 500",{to_string(now)});
        auto rows=DriveDao::files(*db,"(state='pending' AND touched_ms<?) OR (state='trash' AND touched_ms<?) OR "
            "(state='purging' AND touched_ms<=?) ORDER BY touched_ms LIMIT 1 FOR UPDATE SKIP LOCKED",
            {to_string(now-day),to_string(now-30*day),to_string(now)});
        if(rows.empty()){db->commit();break;}
        auto f=rows.front();
        bool retry=false;
        if(!f.object.empty()&&one(*db,"SELECT id FROM qx_drive WHERE object_id=? AND id<>? LIMIT 1 FOR UPDATE",{f.object,f.id}).empty()) {
            // The last reference is locked. A new save must acquire the same
            // source lock. No live object is removed while it can be shared.
            if(f.object==f.id) {
                auto result=media::storage().transfer({relative(f),transfer::hash("drive:"+f.id),f.digest,
                    static_cast<media::Bytes>(f.bytes),0,media::Upload::Action::cancel,{},false});
                retry=result.code!=100;
            }
            auto path=media::storage().find(relative(f));
            if(!path.empty()) {
                std::error_code ec;
                std::filesystem::remove(path,ec);
                if(ec)retry=true;
                else media::discardDigest(path);
            } else if(media::storage().status().missing)retry=true;
        }
        if(retry)write(*db,"UPDATE qx_drive SET state='purging',touched_ms=? WHERE id=?",{to_string(now+600000),f.id});
        else write(*db,"DELETE FROM qx_drive WHERE id=?",{f.id});
        db->commit();
    }
}
}
