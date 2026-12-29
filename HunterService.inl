void parseHunter(const Json::Value& q,Command& c) {
    valid(!c.actor.empty() && c.admin.empty() && c.actor==field(q,"account"));
    auto& cmd=c.hunter;
    const string a=cmd.action=field(q,"action");
    if(a=="load" || a=="world" || a=="friends") return;
    cmd.rev=indexOf(q["rev"],2147483647);
    if(a=="buy") {
        cmd.value=positive(q["value"],3);
        c.amount=positive(q["amount"],1000000);
        c.key=field(q,"key");
        valid(c.key.size()==32 && c.key.find_first_not_of("0123456789abcdef")==string::npos);
        c.key="bh:"+c.key;
    } else if(a=="finish") {
        cmd.seconds=indexOf(q["seconds"],7200);
        cmd.kills=indexOf(q["kills"],620);
        cmd.progress=indexOf(q["progress"],100);
        cmd.elites=indexOf(q["elites"],3);
        valid(q["drops"].isArray() && q["drops"].size()==6);
        for(int i=0;i<6;++i) cmd.drops[i]=indexOf(q["drops"][i],3);
    } else if(a=="stage" || a=="hero" || a=="invest") cmd.value=indexOf(q["value"],8);
    else valid(a=="upgrade" || a=="reset" || a=="start" || a=="route");
}
Json::Value hunterReply(const Result& result) {
    const auto& h=result.hunter;
    const auto& p=h.player;
    Json::Value out;
    out["code"]=100;
    out["balance"]=Json::Int64(result.wallet.balance);
    auto& d=out["player"];
    d["rev"]=p.rev; d["level"]=p.level; d["gold"]=p.gold; d["xp"]=p.xp; d["chips"]=p.chips;
    d["hero"]=p.hero; d["route"]=p.route; d["stage"]=p.stage; d["cleared"]=p.cleared;
    for(int progress:p.progress) d["records"].append(progress);
    d["record"]=*(std::max_element)(p.progress.begin(),p.progress.end()); d["wins"]=p.wins; d["runs"]=p.runs; d["high"]=p.high;
    for(char t:p.talents) d["talents"].append(int(t-'0'));
    d["items"]=Json::Value(Json::arrayValue);
    for(const auto& o:h.orders) d["items"].append(o.sku);
    for(int i=1;i<=3;++i) {
        Json::Value sku;
        sku["id"]=i; sku["name"]=hunterItems[i]; sku["price"]=hunterPrices[i];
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
