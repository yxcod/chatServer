#include "SystemNoticeService.h"
#include "SystemNoticeDao.h"

namespace notices {
Json::Value SystemNoticeService::handle(const Json::Value& input, const std::string& actor) {
    if (actor.empty() || !input.isObject() || !input["op"].isString()) throw 400;
    const auto op = input["op"].asString();
    if (op!="summary" && op!="list" && op!="read") throw 400;
    auto cursor = [&](const char* field) {
        const auto& value = input[field];
        if ((value.type()!=Json::intValue && value.type()!=Json::uintValue) ||
            !value.isInt64() || value.asInt64()<=0) throw 400;
        return value.asInt64();
    };
    const auto before = op=="list" && input.isMember("before") ? cursor("before") : 0;
    const auto through = op=="read" ? cursor("through") : 0;
    const auto page = SystemNoticeDao::load(actor,before,through,op=="list"?20:op=="summary"?1:0);
    Json::Value out;
    out["code"]=100;
    out["latest"]=Json::Int64(page.state.latest);
    out["read"]=Json::Int64(page.state.read);
    out["rows"]=Json::Value(Json::arrayValue);
    for (const auto& item : page.rows) {
        Json::Value row;
        row["seq"]=Json::Int64(item.seq);
        row["kind"]=item.kind;
        row["ref"]=item.reference;
        row["label"]=item.label;
        row["amount"]=item.amount;
        row["at"]=Json::Int64(item.created);
        out["rows"].append(row);
    }
    return out;
}
}
