#include "PointsService.h"
#include "PointsDao.h"
#include "AccessPolicy.h"
#include "ChatManageController.h"
#include <algorithm>

namespace points {
namespace {
void valid(bool condition) { if (!condition) throw 400; }
string field(const Json::Value& q, const char* name) {
    if (!q.isMember(name)) return {};
    valid(q[name].isString());
    return q[name].asString();
}
int positive(const Json::Value& value, int limit) {
    valid((value.type()==Json::intValue || value.type()==Json::uintValue) && value.isInt() &&
          value.asInt()>0 && value.asInt()<=limit);
    return value.asInt();
}
Command parse(const Json::Value& q, const string& actor, const string& admin) {
    valid(q.isObject());
    Command c;
    c.actor=actor; c.admin=admin; c.op=field(q,"op");
    if (!admin.empty()) {
        c.owner=field(q,"id");
        valid(access_policy::positiveId(c.owner) &&
              (c.op=="list" || c.op=="grant" || c.op=="deduct"));
    } else valid(!actor.empty() && (c.op=="list" || c.op=="balance" || c.op=="send" ||
                                  c.op=="detail" || c.op=="claim" || c.op=="return"));
    if (c.op=="list" || c.op=="balance") {
        c.before=field(q,"before");
        valid(c.before.empty() || access_policy::positiveId(c.before));
        c.filter=field(q,"filter");
        valid(c.filter.empty() || c.filter=="in" || c.filter=="out" || (admin.empty() && c.filter=="pending"));
    } else if (c.op=="send" || !admin.empty()) {
        c.note=field(q,"note");
        valid(c.note.size()<=160 && std::none_of(c.note.begin(),c.note.end(),[](unsigned char b){return b<32;}));
        if (!admin.empty()) valid(c.note.find_first_not_of(' ')!=string::npos);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()>=16 && c.key.size()<=64 &&
              c.key.find_first_not_of("0123456789abcdefABCDEF-")==string::npos);
        c.key=(admin.empty()?"user:":"admin:")+c.key;
        if (admin.empty()) {
            c.target=field(q,"target"); c.mode=field(q,"mode");
            c.shares=positive(q["shares"],200);
            valid(!c.target.empty() && c.target.size()<=200 && c.shares<=c.amount);
            if (c.mode=="direct") valid(c.shares==1 && c.target!=actor);
            else {
                const auto group=access_policy::positiveId(c.target);
                valid(group && group<=2147483647 &&
                      (c.mode=="random" || (c.mode=="equal" && c.amount%c.shares==0)));
            }
        }
    } else {
        c.gift=field(q,"gift");
        valid(access_policy::positiveId(c.gift)!=0);
    }
    return c;
}
}
Json::Value PointsService::handle(const Json::Value& q,const string& actor,const string& admin) {
    auto c=parse(q,actor,admin);
    auto result=PointsDao::execute(c);
    ChatWSServer::notifySystemNotices(result.noticeAccounts);
    Json::Value out;
    out["code"]=100;
    if (c.op=="list" || c.op=="balance") {
        out["balance"]=Json::Int64(result.wallet.balance);
        if (c.op=="balance") return out;
        out["pending"]=Json::Int64(result.pending);
        out["more"]=result.entries.size()>20;
        out["rows"]=Json::Value(Json::arrayValue);
        for (const auto& e:result.entries) {
            if (out["rows"].size()==20) break;
            Json::Value row;
            row["id"]=e.id; row["kind"]=e.kind; row["delta"]=e.delta;
            row["after"]=Json::Int64(e.after); row["at"]=Json::Int64(e.created);
            row["state"]=e.state; row["mode"]=e.mode; row["gift"]=e.gift;
            row["peer"]=e.peer; row["groupName"]=e.groupName; row["note"]=e.note;
            out["rows"].append(row);
        }
    } else if (admin.empty()) {
        const auto& g=result.gift;
        out["gift"]=g.id; out["sender"]=g.senderName;
        out["mode"]=g.mode; out["state"]=g.state; out["note"]=g.note;
        out["total"]=g.total; out["shares"]=g.shares; out["available"]=g.available;
        out["expires"]=Json::Int64(g.expires); out["mine"]=result.mine;
        out["canClaim"]=result.canClaim; out["messageId"]=Json::Int64(g.messageId);
        out["group"]=g.group;
        out["receipts"]=Json::Value(Json::arrayValue);
        for(const auto& e:result.entries) {
            Json::Value r;
            r["name"]=e.peer; r["amount"]=e.delta; r["at"]=Json::Int64(e.created);
            r["refund"]=e.kind=="refund";
            out["receipts"].append(r);
        }
        if (c.op=="send") {
            auto& msg=out["message"];
            bool direct=g.mode=="direct";
            msg["type"]=direct?"message":"groupChat";
            msg["msgId"]=Json::Int64(g.messageId); msg["msgContent"]=g.content;
            msg["sendUserId"]=actor; msg["sendTime"]=Json::Int64(g.created);
            msg["sessionId"]=g.session; msg["receiveType"]=direct?1:2;
            if (direct) msg["receiveId"]=c.target;
            else msg["receiveId"]=std::stoi(c.target);
            msg["extendInfo"]="{}"; msg["msgType"]=1; msg["msgStatus"]=1; msg["code"]=100;
            if (result.publish) {
                try { ChatWSServer::publishPoints(g.audience,msg); }
                catch (...) { LOG_WARN << "Points message saved; realtime delivery unavailable"; }
            }
        }
    }
    return out;
}
}
