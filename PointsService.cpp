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
int indexOf(const Json::Value& v,int maxValue) {
    valid((v.type()==Json::intValue || v.type()==Json::uintValue) &&
          v.isInt() && v.asInt()>=0 && v.asInt()<=maxValue);
    return v.asInt();
}
Command parse(const Json::Value& q, const string& actor, const string& admin) {
    valid(q.isObject());
    Command c;
    c.actor=actor; c.admin=admin; c.op=field(q,"op");
    if (c.op=="buyStyle" || c.op=="wearStyle") {
        // Bind a confirmation to the session that opened the preview.
        valid(!actor.empty() && admin.empty() && field(q,"account")==actor);
    }
    if (!admin.empty()) {
        c.owner=field(q,"id");
        valid(access_policy::positiveId(c.owner) &&
              (c.op=="list" || c.op=="grant" || c.op=="deduct"));
    } else if (!actor.empty() && c.op=="shop") {
        return c;
    } else if (!actor.empty() && c.op=="peerStyles") {
        c.target=field(q,"target");
        c.targetGroup=field(q,"group");
        valid(c.target.empty()!=c.targetGroup.empty() && c.target.size()<=200);
        if(c.target.empty()) valid(access_policy::positiveId(c.targetGroup)>0);
        return c;
    } else if (!actor.empty() && c.op=="wearStyle") {
        const auto& styles=q["styles"];
        valid(styles.isArray() && styles.size()==5);
        for(int k=0;k<5;++k) c.outfit.styles[k]=indexOf(styles[k],3);
        c.outfit.revision=indexOf(q["revision"],2147483647);
        return c;
    } else if (!actor.empty() && c.op=="buyStyle") {
        c.suite=positive(q["suite"],3);
        c.part=indexOf(q["part"],5);
        c.catalog=positive(q["catalog"],1000000);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()==32 && c.key.find_first_not_of("0123456789abcdef")==string::npos);
        c.key="shop:"+c.key;
        static const string suites[]={u8"浅海鲸歌",u8"星环漫游",u8"樱糖云梦"};
        static const string parts[]={u8"完整套装",u8"应用配色",u8"聊天背景",u8"聊天气泡",u8"头像框",u8"按键特效"};
        c.note=suites[c.suite-1]+" · "+parts[c.part];
        return c;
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
    if(c.op=="peerStyles") {
        auto& rows=out["rows"];
        rows=Json::Value(Json::arrayValue);
        for(const auto& peer:result.peers) {
            Json::Value row;
            row["account"]=peer.account; row["bubble"]=peer.bubble; row["frame"]=peer.frame;
            rows.append(row);
        }
        return out;
    }
    if(c.op=="shop" || c.op=="buyStyle" || c.op=="wearStyle") {
        out["catalog"]=catalogVersion;
        out["balance"]=Json::Int64(result.wallet.balance);
        out["revision"]=Json::Int64(result.outfit.revision);
        out["receipt"]=result.receipt;
        for(int n:bundlePrices) out["bundles"].append(n);
        for(int n:piecePrices) out["prices"].append(n);
        for(int n:result.unlocked) out["unlocked"].append(n);
        for(int n:result.spent) out["spent"].append(n);
        for(int n:result.outfit.styles) out["styles"].append(n);
        auto& rows=out["orders"];
        rows=Json::Value(Json::arrayValue);
        for(const auto& order:result.orders) {
            Json::Value row;
            row["id"]=order.entryId; row["suite"]=order.suite; row["part"]=order.part;
            row["at"]=Json::Int64(order.entry.created); row["amount"]=-order.entry.delta;
            row["note"]=order.entry.note; row["after"]=Json::Int64(order.entry.after);
            rows.append(row);
        }
        return out;
    }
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
