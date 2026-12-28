#include "PlanService.h"
#include "PlanModel.h"
#include "DatabaseConnectionPool.h"
#include "SystemNoticeDao.h"
#include "MediaStorage.h"
#include "ChatManageController.h"
#include "JPushService.h"
#include <drogon/utils/Utilities.h>
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include <fstream>
#include <sstream>
#include <set>
namespace plans {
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

struct PlanDao {
    static PlanModel load(Db& db,const string& id,bool lock) {
        PlanModel p{};
        read(db,string("SELECT id,owner_name,request_id,version_no,next_ms,document FROM qx_plan WHERE id=?")+
             (lock?" FOR UPDATE":""),{id},[&](Row& r){
            p={col(r,1),col(r,2),col(r,3),r.getInt64(4),{},col(r,6)};
            if (!r.isNull(5)) p.next=r.getInt64(5);
        });
        check(!id.empty() && p.id==id,404);
        return p;
    }
    static std::vector<PlanMemberModel> members(Db& db,const string& id,bool lock) {
        std::vector<PlanMemberModel> result;
        read(db,string("SELECT plan_id,account,state FROM qx_plan_member WHERE plan_id=? ORDER BY account")+(lock?" FOR SHARE":""),{id},
             [&](Row& r){result.push_back({col(r,1),col(r,2),col(r,3)});});
        return result;
    }
    static std::vector<PlanShareModel> shares(Db& db,const string& key,bool byPlan) {
        std::vector<PlanShareModel> result;
        read(db,string("SELECT token,plan_id,audience,target,options_json,COALESCE(frozen,'') FROM qx_plan_share WHERE ")+
             (byPlan?"plan_id=?":"token=?"),{key},[&](Row& r){
            result.push_back({col(r,1),col(r,2),col(r,3),col(r,4),col(r,5),col(r,6)});
        });
        return result;
    }
    static void save(Db& db,const PlanModel& p) {
        check(write(db,"UPDATE qx_plan SET version_no=version_no+1,next_ms=NULLIF(?,''),document=? WHERE id=? AND version_no=?",
            {p.next?to_string(*p.next):"",p.document,p.id,to_string(p.version)})==1,409);
    }
};
string encode(const V& v) {
    Json::StreamWriterBuilder b; b["indentation"]=""; b["emitUTF8"]=true;
    return Json::writeString(b,v);
}
V parse(const string& s) {
    std::istringstream in(s); V v; in>>v; return v;
}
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
bool allowed(Db& db,const PlanShareModel& s,const string& owner,const string& actor) {
    if (owner==actor) return true;
    if (one(db,"SELECT 1 FROM login WHERE userAccount=? AND isBan=0",{owner}).empty()) return false;
    if (blocked(db,owner,actor)) return false;
    if (s.audience=="friend") return actor==s.target && friends(db,owner,actor);
    if (s.audience=="group") return inGroup(db,actor,s.target) && inGroup(db,owner,s.target);
    return s.audience=="moment" && friends(db,owner,actor) &&
        !one(db,"SELECT 1 FROM moment WHERE authorUserName=? AND content=? AND status=0 AND visibility IN (0,1) LIMIT 1",
         {owner,u8"[计划导图] "+s.token}).empty();
}
struct Delivery {
    Args names;
    int station=-1;
    void add(Db& db,const string& account,const string& kind,const string& plan,const string& label,Number now,int position=0) {
        if (station<0) station=position;
        else if (station!=position) station=0;
        auto id=one(db,"SELECT id FROM login WHERE userAccount=? AND isBan=0",{account});
        if (!id.empty()) names.push_back(notices::SystemNoticeDao::append(db,{id,0,kind,plan,label,position,now}));
    }
    void send(const string& plan) const {
        if (names.empty()) return;
        ChatWSServer::notifySystemNotices(names);
        V extras; extras["eventType"]="plan"; extras["planId"]=plan;
        if (station>0) extras["station"]=station;
        // Failure to enqueue a push must not turn a committed business write into a failed reply.
        try { JPushService::pushToUsers(names,u8"计划导图",u8"有新的计划提醒，点击查看",extras); }
        catch (...) { LOG_WARN << "Plan push unavailable; notice already stored"; }
    }
};
V assigned(const V& node,const V& people) {
    V ids(Json::arrayValue);
    for (const auto& m:people)
        if (m["state"]=="active" && (node["who"]=="*" || node["who"]==m["id"])) ids.append(m["id"]);
    return ids;
}
V peopleFor(Db& db,const PlanModel& p,bool lock=false) {
    V people(Json::arrayValue);
    for (auto& m:PlanDao::members(db,p.id,lock)) {
        V user; user["id"]=m.account; user["state"]=m.state; people.append(user);
    }
    return people;
}
// Serialize exactly what the current viewer can see. Never send raw documents to link holders.
V present(const PlanModel& p,const V& doc,const V& people,Number now,const V* opts=nullptr) {
    V out; out["title"]=doc["title"]; out["nodes"]=V(Json::arrayValue);
    if (!opts) {
        out["owner"]=p.owner; out["id"]=p.id; out["version"]=Json::Int64(p.version); out["people"]=people;
    }
    for (const auto& n:doc["nodes"]) {
        V item;
        auto ids=assigned(n,people);
        int done=0,miss=0;
        V photos(Json::arrayValue);
        for (const auto& id:ids) {
            auto a=id.asString();
            auto& result=n["marks"][a];
            if (result["status"]=="done") ++done;
            if (result["status"]=="miss") ++miss;
            if (result["photo"].isString() && (!opts || (a==p.owner && (*opts)["photos"]==true)))
                photos.append(result["photo"]);
        }
        item["photos"]=photos;
        item["title"]=n["title"];
        item["done"]=done; item["count"]=ids.size();
        bool past=n["due"].asInt64()<=now;
        item["status"]=done && done==int(ids.size())?"done":miss?"miss":past?"late":"todo";
        if (!opts) {
            item["who"]=n["who"]; item["marks"]=n["marks"]; item["assigned"]=ids;
            item["lead"]=n["lead"];
        }
        if (!opts || (*opts)["time"]==true) item["due"]=n["due"];
        if (!opts || (*opts)["place"]==true) {
            item["place"]=n["place"];
            if (n.isMember("lat")) {item["lat"]=n["lat"]; item["lng"]=n["lng"];}
        }
        if (!opts || (*opts)["detail"]==true) item["detail"]=n["detail"];
        out["nodes"].append(item);
        out["ended"]=past;
    }
    return out;
}
Number alarm(const V& n) {return n["due"].asInt64()-(n["early"]==true?0:n["lead"].asInt64()*60000);}
string nextTime(const V& doc) {
    Number t=0;
    for (const auto& n:doc["nodes"])
        if (n["fired"]!=true && (!t || alarm(n)<t)) t=alarm(n);
    return t?to_string(t):"";
}
void persist(Db& db,PlanModel& p,const V& doc) {
    auto t=nextTime(doc);
    p.next.reset(); if (!t.empty()) p.next=std::stoll(t);
    p.document=encode(doc); PlanDao::save(db,p); ++p.version;
}
// Keep the combined plan and node label inside system_notice.label even
// for clients submitting ASCII-only titles at the maximum byte length.
string titleOf(const V& input) {
    auto text=field(input,"title",160);
    check(std::count_if(text.begin(),text.end(),[](unsigned char c){return (c&0xc0)!=0x80;})<=120,400);
    return text;
}
V validate(const V& input,const std::set<string>& accounts,Number now) {
    V doc; doc["title"]=titleOf(input);
    auto& nodes=input["nodes"];
    check(nodes.isArray() && nodes.size()>=1 && nodes.size()<=50,400);
    Number last=now;
    for (auto& raw:nodes) {
        V n;
        n["title"]=titleOf(raw);
        n["place"]=field(raw,"place",400,true); n["detail"]=field(raw,"detail",2000,true);
        if (raw.isMember("lat")) {
            check(raw["lat"].isNumeric() && raw["lng"].isNumeric() &&
                 std::abs(raw["lat"].asDouble())<=90 && std::abs(raw["lng"].asDouble())<=180,400);
            n["lat"]=raw["lat"]; n["lng"]=raw["lng"];
        }
        auto who=field(raw,"who",64);
        check(who=="*" || accounts.count(who),400);
        n["who"]=who;
        check(raw["due"].isInt64() && raw["due"].asInt64()>last && raw["due"].asInt64()-now<5LL*366*86400000,422);
        last=raw["due"].asInt64(); n["due"]=raw["due"];
        auto lead=raw.get("lead",0);
        check(lead.isInt() && lead.asInt()>=0 && lead.asInt()<=1440,400);
        n["lead"]=lead; n["early"]=alarm(n)<=now;
        n["marks"]=V(Json::objectValue);
        doc["nodes"].append(n);
    }
    return doc;
}
media::Path photoPath(const string& id,const string& file) {
    return media::Path("planData")/id/(file+".jpg");
}
void getPhoto(V& out,const V& view,const string& id,const string& file) {
    for (auto& n:view["nodes"]) for (auto& f:n["photos"]) if (f==file) {
        std::ifstream input(media::storage().find(photoPath(id,file)),std::ios::binary);
        check(input.good(),404);
        std::ostringstream buf; buf<<input.rdbuf();
        out["photo"]=drogon::utils::base64Encode(buf.str()); return;
    }
    throw 403;
}
V run(Db& db,const V& b,const string& actor,Delivery& notify,media::Path& added,media::Path& removed) {
    check(!actor.empty() && one(db,"SELECT userAccount FROM login WHERE userAccount=? AND isBan=0",{actor})==actor);
    V out; out["code"]=100;
    auto op=field(b,"op",16);
    auto now=clockMs(db); out["now"]=Json::Int64(now);
    if (op=="list") {
        auto before=field(b,"before",20,true);
        if (before.empty()) before="18446744073709551615";
        Args ids;
        read(db,"SELECT plan_id FROM qx_plan_member WHERE account=? AND plan_id<CAST(? AS UNSIGNED) "
             "ORDER BY plan_id DESC LIMIT 31",{actor,before},[&](Row& r){ids.push_back(col(r,1));});
        out["plans"]=V(Json::arrayValue);
        if (ids.size()>30) {ids.pop_back(); out["before"]=ids.back();}
        for (auto& id:ids) {
            auto p=PlanDao::load(db,id,false);
            if (p.owner!=actor && (blocked(db,p.owner,actor) || one(db,"SELECT 1 FROM login WHERE userAccount=? AND isBan=0",{p.owner}).empty())) continue;
            auto members=peopleFor(db,p);
            V item=present(p,parse(p.document),members,now);
            for (const auto& u:members) if (u["id"]==actor && u["state"]=="pending") {
                item["pending"]=true; item["count"]=item["nodes"].size();
                item["nodes"]=V(Json::arrayValue);
                break;
            }
            // Lists need titles and progress only, including invitations.
            for (auto& n:item["nodes"]) {
                V summary; for(auto k:{"title","due","status"}) summary[k]=n[k]; n=summary;
            }
            item.removeMember("people"); out["plans"].append(item);
        }
        return out;
    }
    if (op=="create") {
        auto request=field(b,"request",64);
        auto existing=one(db,"SELECT id FROM qx_plan WHERE owner_name=? AND request_id=?",{actor,request});
        if (!existing.empty()) {out["id"]=existing; return out;}
        auto& invited=b["invite"];
        check(invited.isArray() && invited.size()<=12,400);
        std::set<string> accounts{actor};
        for (auto& a:invited) {
            check(a.isString() && a.asString().size()<=64 && accounts.insert(a.asString()).second,400);
            auto name=a.asString();
            check(friends(db,actor,name) && !blocked(db,actor,name) &&
                 one(db,"SELECT userAccount FROM login WHERE userAccount=? AND isBan=0",{name})==name);
        }
        auto doc=validate(b,accounts,now);
        write(db,"INSERT INTO qx_plan(owner_name,request_id,document,next_ms) VALUES(?,?,?,?)",
            {actor,request,encode(doc),nextTime(doc)});
        auto id=one(db,"SELECT LAST_INSERT_ID()");
        for (auto& a:accounts) {
            write(db,"INSERT INTO qx_plan_member(plan_id,account,state) VALUES(?,?,?)",{id,a,a==actor?"active":"pending"});
            if (a!=actor) notify.add(db,a,"plan_invite",id,doc["title"].asString(),now);
        }
        out["id"]=id; return out;
    }
    if (op=="view" || op=="image") {
        auto token=field(b,"token",32);
        auto shares=PlanDao::shares(db,token,false);
        check(shares.size()==1 && shares.front().token==token,404);
        const auto& s=shares.front();
        auto p=PlanDao::load(db,s.plan,false);
        check(allowed(db,s,p.owner,actor));
        auto options=parse(s.options);
        V v=s.frozen.empty()?present(p,parse(p.document),peopleFor(db,p),now,&options):parse(s.frozen);
        v["snapshot"]=!s.frozen.empty(); v["copy"]=options["copy"]==true;
        if (op=="image") getPhoto(out,v,p.id,field(b,"file",32)); else out["plan"]=v;
        return out;
    }
    auto id=field(b,"id",20);
    auto p=PlanDao::load(db,id,op!="get" && op!="photo");
    auto doc=parse(p.document), members=peopleFor(db,p,op!="get" && op!="photo");
    bool owner=p.owner==actor;
    check(owner || (!blocked(db,p.owner,actor) && !one(db,"SELECT 1 FROM login WHERE userAccount=? AND isBan=0",{p.owner}).empty()));
    string state;
    for (auto& m:members) if (m["id"]==actor) state=m["state"].asString();
    check(!state.empty());
    if (state=="pending") {
        if (op=="join" || op=="decline") {
            if (op=="join") {
                check(friends(db,p.owner,actor));
                check(doc["nodes"][doc["nodes"].size()-1]["due"].asInt64()>now,422);
                write(db,"UPDATE qx_plan_member SET state='active' WHERE plan_id=? AND account=?",{id,actor});
            } else {
                write(db,"DELETE FROM qx_plan_member WHERE plan_id=? AND account=?",{id,actor});
                for (auto& n:doc["nodes"]) if (n["who"]==actor) n["who"]=p.owner;
            }
            persist(db,p,doc); return out;
        }
        check(op=="get");
        out["plan"]["pending"]=true; out["plan"]["title"]=doc["title"]; out["plan"]["owner"]=p.owner;
        out["plan"]["count"]=doc["nodes"].size();
        out["plan"]["ended"]=doc["nodes"][doc["nodes"].size()-1]["due"].asInt64()<=now;
        return out;
    }
    if (op=="get" || op=="photo") {
        auto view=present(p,doc,members,now);
        if (op=="photo") {getPhoto(out,view,id,field(b,"file",32));return out;}
        if (owner) for (auto& s:PlanDao::shares(db,id,true)) {
            V row; row["token"]=s.token; row["scope"]=s.audience; row["target"]=s.target;
            row["snapshot"]=!s.frozen.empty(); view["shares"].append(row);
        }
        out["plan"]=view; return out;
    }
    if (op=="revoke") {
        check(owner); write(db,"DELETE FROM qx_plan_share WHERE plan_id=? AND token=?",{id,field(b,"token",32)});
        return out;
    }
    check(b["version"].isInt64() && b["version"].asInt64()==p.version,409);
    now=clockMs(db);
    if (op=="share") {
        check(owner);
        auto scope=field(b,"scope",10),target=field(b,"target",64,true),token=uuid();
        check((scope=="friend" && friends(db,actor,target) && !blocked(db,actor,target)) ||
            (scope=="group" && inGroup(db,actor,target)) || (scope=="moment" && target.empty()));
        V options(Json::objectValue);
        for (auto k:{"time","place","detail","photos","copy"}) options[k]=b[k]==true;
        bool freeze=b["snapshot"]==true;
        if (freeze) options["photos"]=false;
        auto frozen=freeze?encode(present(p,doc,members,now,&options)):"";
        write(db,"INSERT INTO qx_plan_share(token,plan_id,audience,target,options_json,frozen) VALUES(?,?,?,?,?,NULLIF(?,''))",
            {token,id,scope,target,encode(options),frozen});
        out["token"]=token; return out;
    }
    if (op=="shift") {
        check(owner && b["minutes"].isInt());
        auto minutes=b["minutes"].asInt();
        check(minutes>0 && minutes<=43200,400);
        bool shifted=false;
        for (auto& n:doc["nodes"]) {
            if (n["due"].asInt64()<=now) continue;
            n["due"]=Json::Int64(n["due"].asInt64()+minutes*60000LL);
            shifted=true;
        }
        check(shifted,422);
    } else if (op=="mark") {
        check(b["index"].isUInt() && b["index"].asUInt()<doc["nodes"].size(),400);
        auto& n=doc["nodes"][b["index"].asUInt()];
        check(n["who"]=="*" || n["who"]==actor);
        auto status=field(b,"status",8);
        check(status=="done" || status=="miss" || status=="undo",400);
        auto& marks=n["marks"]; auto old=marks[actor];
        V result; result["status"]=status; result["at"]=Json::Int64(now);
        if (status=="done" && b.isMember("photo")) {
            auto data=drogon::utils::base64Decode(field(b,"photo",1000000));
            check(data.size()>4 && data.substr(0,3)=="\xff\xd8\xff" && data.substr(data.size()-2)=="\xff\xd9",400);
            auto name=uuid(); auto saved=media::storage().save({{photoPath(id,name),data}});
            check(saved.outcome==media::Outcome::saved,saved.outcome==media::Outcome::full?507:503);
            added=saved.files.at(0); result["photo"]=name;
        } else if (status=="done" && b["removePhoto"]!=true && old["photo"].isString()) result["photo"]=old["photo"];
        if (old["photo"].isString() && result.get("photo","")!=old["photo"])
            removed=media::storage().find(photoPath(id,old["photo"].asString()));
        if (status=="undo") marks.removeMember(actor); else marks[actor]=result;
    } else throw 400;
    persist(db,p,doc);
    return out;
}
}
V PlanService::handle(const V& b,const string& actor) {
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    Delivery notify; media::Path added,removed;
    std::error_code ec; V out;
    try {
        out=run(*db,b,actor,notify,added,removed);
        db->commit();
    } catch (...) {
        if (!added.empty()) std::filesystem::remove(added,ec);
        throw;
    }
    if (!removed.empty()) std::filesystem::remove(removed,ec);
    notify.send(out.get("id","").asString());
    return out;
}
bool PlanService::tick() {
    for (int i=0;i<50;++i) {
        auto db=DatabaseConnectionPool::instance().acquire();
        db->setAutoCommit(false);
        auto now=clockMs(*db);
        auto id=one(*db,"SELECT id FROM qx_plan WHERE next_ms<=? ORDER BY next_ms,id LIMIT 1 FOR UPDATE SKIP LOCKED",{to_string(now)});
        if (id.empty()) {db->commit();return false;}
        auto p=PlanDao::load(*db,id,true);
        if (one(*db,"SELECT 1 FROM login WHERE userAccount=? AND isBan=0",{p.owner}).empty()) {
            write(*db,"UPDATE qx_plan SET next_ms=NULL WHERE id=?",{id});
            db->commit(); continue;
        }
        auto doc=parse(p.document), people=peopleFor(*db,p,true);
        Delivery notify;
        int station=0;
        for (auto& n:doc["nodes"]) {
            ++station;
            if (n["fired"]==true || alarm(n)>now) continue;
            bool due=n["due"].asInt64()<=now;
            for (auto& a:assigned(n,people)) {
                auto user=a.asString();
                if (!n["marks"].isMember(user) && (user==p.owner || !blocked(*db,p.owner,user)))
                    notify.add(*db,user,due?"plan_due":"plan_soon",id,
                        doc["title"].asString()+" · "+n["title"].asString(),now,station);
            }
            n["early"]=true; n["fired"]=due;
        }
        auto next=nextTime(doc);
        // Reminder bookkeeping does not invalidate an open check-in sheet.
        write(*db,"UPDATE qx_plan SET next_ms=NULLIF(?,''),document=? WHERE id=?",{next,encode(doc),id});
        db->commit();
        std::sort(notify.names.begin(),notify.names.end());
        notify.names.erase(std::unique(notify.names.begin(),notify.names.end()),notify.names.end());
        notify.send(id);
    }
    return true;
}
}
