namespace gameapi {
using namespace livegames;
Request command(const Value& q,const string& admin){
    need(q.isObject());Request c;
    c.op=title(q["op"]);c.actor=admin;
    if(admin.empty())need(c.op=="manifest"||c.op=="chunk",403);
    if(c.op=="index")return c;
    c.game=title(q["game"]);need(slug(c.game));
    if(c.op=="mail" || c.op=="suspend" || c.op=="restore"){
        need(c.game=="bug_hunter" && !admin.empty(),403);
        c.owner=title(q["owner"],19);
        need(c.owner.find_first_not_of("0123456789")==string::npos && (c.owner=="0"||c.owner[0]!='0'));
        if(c.op=="mail"){
            c.title=title(q["title"],45);
            c.gold=num(q["gold"],1,10000);
            c.key=title(q["key"],32);
            need(c.key.size()==32 && c.key.find_first_not_of("0123456789abcdef")==string::npos);
        }else need(c.owner!="0");
    }else if(c.op=="chunk"){
        c.hash=title(q["hash"],64);c.offset=num(q["offset"],0,8388608);
        c.revision=num(q["revision"],1,2000000000);
    }else if(c.op=="publish"||c.op=="tune"||c.op=="rollback"){
        c.head=num(q["head"],0,2000000000);
        if(c.op=="rollback")c.revision=num(q["revision"],1,c.head);
        else {
            c.tuning=q["tuning"];livegames::array(c.tuning,0,240);
            if(c.op=="publish"){
                c.folder=title(q["folder"]);need(slug(c.folder));c.digest=title(q["digest"],64);
            }
        }
    }else need(c.op=="detail"||c.op=="manifest");
    return c;
}
Value describe(const ReleaseModel& m,bool publicOnly=false){
    Value v;v["revision"]=m.revision;
    if(!m.revision && m.manifest.empty())return v;
    if(!publicOnly){
        v["folder"]=m.folder;v["actor"]=m.actor;v["reason"]=m.reason;v["created"]=Json::Int64(m.created);
    }
    if(!m.manifest.empty()){
        v["tuning"]=parse(m.tuning);
        if(publicOnly){v["manifest"]=m.manifest;v["signature"]=m.signature;}
        else {v["data"]=parse(m.manifest);v["digest"]=digest(m.manifest);}
    }
    return v;
}
Value reply(const Request& q,const Report& out){
    Value v;v["code"]=100;
    if(q.op=="chunk"){v["chunk"]=theme_packs::base64Encode(out.chunk);return v;}
    v["current"]=describe(out.current,q.actor.empty());
    if(q.actor.empty())return v;
    for(auto k:{"channels","candidates","invalid","history","players"})v[k]=Value(Json::arrayValue);
    for(auto& c:out.channels){Value x;x["game"]=c.game;x["head"]=c.head;v["channels"].append(x);}
    for(auto& c:out.candidates)v["candidates"].append(describe(c));
    for(auto& f:out.invalid)v["invalid"].append(f);
    for(auto& h:out.history)v["history"].append(describe(h));
    v["users"]=Json::Int64(out.users);v["runs"]=Json::Int64(out.runs);
    v["sales"]=Json::Int64(out.sales);v["spent"]=Json::Int64(out.spent);
    for(auto& p:out.players){
        Value r;r["owner"]=p.owner;r["gear"]=p.gear;r["banned"]=p.banned;r["nick"]=p.nick;r["level"]=p.level;r["score"]=p.score;r["wins"]=p.wins;r["cleared"]=p.cleared;
        r["played"]=Json::Int64(p.played);v["players"].append(r);
    }
    return v;
}
}
