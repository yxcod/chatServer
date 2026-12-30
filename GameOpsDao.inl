// The game registry and release history are shared across adapters.
namespace ops {
using namespace livegames;
void summary(Db& db,Report& out,const string& game){
    if(game!="bug_hunter")return;
    read(db,"SELECT COUNT(*),COALESCE(SUM(runs),0) FROM bh_player",{},[&](Row& r){
        out.users=r.getInt64(1);out.runs=r.getInt64(2);
    });
    read(db,"SELECT COUNT(*),COALESCE(-SUM(delta),0) FROM point_entry WHERE request_key LIKE 'bh:%'",{},[&](Row& r){
        out.sales=r.getInt64(1);out.spent=r.getInt64(2);
    });
    read(db,"SELECT COALESCE(NULLIF(u.nickName,''),'Player'),p.lv,p.high_score,p.wins,"
        "GREATEST(p.cleared,COALESCE(x.cleared,0)),p.played_ms,p.owner_id,COALESCE(b.payload,'{}'),COALESCE(b.banned,0) "
        "FROM bh_player p JOIN login l ON l.id=p.owner_id LEFT JOIN bh_season b ON b.owner_id=p.owner_id "
        "LEFT JOIN userinfo u ON u.userName=l.userAccount LEFT JOIN bh_online x ON p.owner_id=x.owner_id "
        "WHERE l.isBan=0 ORDER BY p.high_score DESC,p.owner_id LIMIT 100",{},[&](Row& r){
        auto s=parse(col(r,8));
        out.players.push_back({col(r,7),int(s["bag"].size()),r.getInt(9)!=0,col(r,1),(std::max)(r.getInt(2),s["level"].asInt()),r.getInt(3),r.getInt(4),r.getInt(5),r.getInt64(6)});
    });
}
Report run(Db& db,const Request& q){
    Report out;
    auto game=q.game;
    if(q.op=="mail"||q.op=="suspend"||q.op=="restore"){
        if(q.owner!="0")need(one(db,"SELECT owner_id FROM bh_player WHERE owner_id=? FOR UPDATE",{q.owner})==q.owner,404);
        if(q.op=="mail"){
            write(db,"INSERT INTO bh_mail(recipient,title,gold,actor,created_ms,request_key) VALUES(?,?,?,?,?,?) "
                "ON DUPLICATE KEY UPDATE id=id",{q.owner,q.title,to_string(q.gold),q.actor,to_string(clockMs(db)),q.key});
            need(one(db,"SELECT request_key FROM bh_mail WHERE request_key=? AND recipient=? AND title=? AND gold=? AND actor=?",
                {q.key,q.owner,q.title,to_string(q.gold),q.actor})==q.key,409);
        }else write(db,"INSERT INTO bh_season(owner_id,payload,banned) VALUES(?,'{}',?) ON DUPLICATE KEY UPDATE banned=VALUES(banned)",
             {q.owner,q.op=="suspend"?"1":"0"});
        return out;
    }
    if(q.op=="index"){
        std::map<string,int> registry;
        if(fs::is_directory(root()))for(auto& d:fs::directory_iterator(root())){
            auto id=d.path().filename().u8string();
            if(!d.is_symlink()&&d.is_directory()&&slug(id))registry[id]=0;
        }
        read(db,"SELECT game,head FROM game_channel",{},[&](Row& r){registry[col(r,1)]=r.getInt(2);});
        for(const auto& pair:registry)out.channels.push_back({pair.first,pair.second});
        return out;
    }
    if(q.op=="chunk"){
        auto m=release(db,game,q.revision);
        const auto d=parse(m.manifest);
        for(auto& f:d["files"])if(f["hash"]==q.hash){
            auto file=directory(game,m.folder)/f["name"].asString();
            int n=f["bytes"].asInt();
            need(!fs::is_symlink(file)&&fs::is_regular_file(file)&&fs::file_size(file)==size_t(n),404);
            need(q.offset<n);
            std::ifstream in(file,std::ios::binary);
            out.chunk.resize((std::min)(196608,n-q.offset));
            need(bool(in.seekg(q.offset).read(out.chunk.data(),static_cast<std::streamsize>(out.chunk.size()))),404);
            return out;
        }
        throw 404;
    }
    const bool publish=q.op=="publish"||q.op=="rollback"||q.op=="tune";
    if(publish)write(db,"INSERT IGNORE INTO game_channel(game) VALUES(?)",{game});
    int head=current(db,game,publish);
    auto& live=out.current;
    live=release(db,game,head);
    if(q.op=="manifest")return out;
    if(publish){
        need(q.head==head,409);
        ReleaseModel next;
        if(q.op=="publish"){
            need(one(db,"SELECT revision FROM game_release WHERE game=? AND folder=? LIMIT 1",{game,q.folder}).empty(),409);
            next=scan(game,q.folder);
            need(digest(next.manifest)==q.digest,409);
            auto data=parse(next.manifest);
            // A version is immutable. Never reuse a hero, chapter or SKU slot.
            auto previous=one(db,"SELECT revision FROM game_release WHERE game=? AND reason='publish' ORDER BY revision DESC LIMIT 1",{game});
            if(!previous.empty()){
                auto latest=release(db,game,std::stoi(previous));
                auto old=parse(latest.manifest);
                need(data["version"].asInt()>old["version"].asInt(),409);
                if(game=="bug_hunter"){
                    for(auto key:{"goods","heroes","stages","enemies"}){
                        need(data[key].size()>=old[key].size(),409);
                        for(unsigned i=0;i<old[key].size();++i)
                            for(auto attr:{"name","sku","kind","gold","parts","chips"})if(old[key][i].isMember(attr))
                                need(old[key][i][attr]==data[key][i][attr],409);
                    }
                }
            }
        }else{
            need(head>0,409);
            next=q.op=="rollback"?release(db,game,q.revision):live;
            need(scan(game,next.folder).manifest==next.manifest,409);
        }
        if(q.op!="rollback"){
            if(game!="bug_hunter")need(q.tuning.empty());
            next.tuning=compact(q.tuning);
        }
        effective(next);
        next.revision=head+1;next.actor=q.actor;next.created=clockMs(db);
        next.reason=q.op=="rollback"?"rollback #"+to_string(q.revision):q.op;
        need(write(db,"INSERT INTO game_release(game,revision,folder,manifest,signature,tuning,actor,reason,created_ms) VALUES(?,?,?,?,?,?,?,?,?)",
             {game,to_string(next.revision),next.folder,next.manifest,next.signature,next.tuning,next.actor,next.reason,to_string(next.created)})==1,500);
        need(write(db,"UPDATE game_channel SET head=? WHERE game=? AND head=?",{to_string(next.revision),game,to_string(head)})==1,409);
        live=next;
        return out;
    }
    need(q.op=="detail");
    // Published directories are immutable. Only re-read them on explicit rollback or tuning.
    std::set<string> released;
    read(db,"SELECT DISTINCT folder FROM game_release WHERE game=?",{game},[&](Row& r){released.insert(col(r,1));});
    auto dir=root()/game;
    if(fs::is_directory(dir)&&!fs::is_symlink(dir))for(auto& f:fs::directory_iterator(dir)){
        if(!f.is_directory()||f.is_symlink())continue;
        auto name=f.path().filename().u8string();
        if(!slug(name)||released.count(name))continue;
        try{out.candidates.push_back(scan(game,name));}
        catch(...){out.invalid.push_back(name);}
    }
    read(db,"SELECT revision,folder,actor,reason,created_ms FROM game_release WHERE game=? ORDER BY revision DESC LIMIT 100",{game},[&](Row& r){
        ReleaseModel h;h.game=game;h.revision=r.getInt(1);h.folder=col(r,2);h.actor=col(r,3);h.reason=col(r,4);h.created=r.getInt64(5);
        out.history.push_back(h);
    });
    summary(db,out,game);
    return out;
}
}
