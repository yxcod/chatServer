void parseHunter(const Json::Value& q,Command& c) {
    valid(!c.actor.empty() && c.admin.empty() && c.actor==field(q,"account"));
    auto& cmd=c.hunter;
    const string a=cmd.action=field(q,"action");
    if(q.isMember("release")){
        cmd.release=indexOf(q["release"],2000000000);
        cmd.client=positive(q["client"],100000);
    }
    if(q.isMember("mode"))cmd.mode=indexOf(q["mode"],2);
    if(q.isMember("tier"))cmd.tier=indexOf(q["tier"],2);
    if(q.isMember("ticket")){cmd.ticket=field(q,"ticket");valid(cmd.ticket.size()==32);}
    if(a=="load" || a=="world" || a=="friends") return;
    cmd.rev=indexOf(q["rev"],2147483647);
    if(a=="buy") {
        cmd.value=positive(q["value"],128);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()==32 && c.key.find_first_not_of("0123456789abcdef")==string::npos);
        c.key="bh:"+c.key;
    } else if(a=="finish") {
        cmd.seconds=indexOf(q["seconds"],7200);
        cmd.kills=indexOf(q["kills"],cmd.client>=8?30000:(cmd.release>0?1240:620));
        cmd.progress=indexOf(q["progress"],100);
        cmd.elites=indexOf(q["elites"],3);
        valid(q["drops"].isArray() && q["drops"].size()==6);
        for(int i=0;i<6;++i) cmd.drops[i]=indexOf(q["drops"][i],3);
    } else if(a=="stage" || a=="hero" || a=="invest") cmd.value=indexOf(q["value"],100);
    else if(a=="equip"||a=="lock"||a=="salvage"||a=="best"||a=="forge"||a=="merge"||a=="claim"||
            a=="partner"||a=="ascend"||a=="reroll"||a=="presetSave"||a=="presetLoad"||a=="specialize"||
            a=="pet"||a=="mail"||a=="wear"||a=="master")cmd.value=indexOf(q["value"],2000000000);
    else valid(a=="upgrade" || a=="reset" || a=="start" || a=="route");
}
Json::Value hunterReply(const Result& result) {
    const auto& h=result.hunter;
    const auto& p=h.player;
    Json::Value out;
    out["code"]=100;
    out["balance"]=Json::Int64(result.wallet.balance);
    auto& d=out["player"];
    if(!h.season.payload.empty())d["season"]=livegames::parse(h.season.payload);
    d["rev"]=p.rev; d["level"]=p.level; d["gold"]=p.gold; d["xp"]=p.xp; d["chips"]=p.chips;
    d["hero"]=p.hero; d["route"]=p.route; d["stage"]=p.stage; d["cleared"]=p.cleared;
    for(int progress:p.progress) d["records"].append(progress);
    d["record"]=*(std::max_element)(p.progress.begin(),p.progress.end()); d["wins"]=p.wins; d["runs"]=p.runs; d["high"]=p.high;
    for(char t:p.talents) d["talents"].append(int(t-'0'));
    d["items"]=Json::Value(Json::arrayValue);
    for(const auto& o:h.orders) d["items"].append(o.sku);
    for(const auto& g:h.products) {
        Json::Value sku;
        sku["id"]=g.sku; sku["name"]=g.name; sku["price"]=g.price;sku["active"]=g.active;
        out["catalog"].append(sku);
    }
    out["rows"]=Json::Value(Json::arrayValue);
    for(const auto& r:h.ranks) {
        Json::Value row;
        row["name"]=r.name; row["hero"]=r.hero; row["level"]=r.level; row["cleared"]=r.cleared;
        row["high"]=r.high; row["wins"]=r.wins; row["self"]=r.self; row["played"]=Json::Int64(r.played);
        out["rows"].append(row);
    }
    out["earned"].append(h.earnedGold); out["earned"].append(h.earnedChips); out["earned"].append(h.earnedXp);
    out["score"]=h.score;
    return out;
}
