// Included in PointsDao's private namespace so that the account row lock,
// wallet posting, immutable receipt and inventory share one DB transaction.
void hunter(Db& db,const Command& c,Result& out) {
    auto& h=out.hunter;
    auto& p=h.player;
    const auto& cmd=c.hunter;
    const auto& a=cmd.action;
    p.owner=out.wallet.owner;
    const string id=p.owner;
    write(db,"INSERT IGNORE INTO bh_player(owner_id) VALUES(?)",{id});
    bool found=false;
    read(db,"SELECT revision,lv,gold,xp,chips,talents,hero,route,stage,cleared,progress,wins,runs,"
            "high_score,started_ms,played_ms,lava_progress,gate_progress FROM bh_player WHERE owner_id=? FOR UPDATE",{id},[&](Row& r){
        found=true;
        p.rev=r.getInt(1); p.level=r.getInt(2); p.gold=r.getInt(3); p.xp=r.getInt(4); p.chips=r.getInt(5);
        p.talents=col(r,6); p.hero=r.getInt(7); p.route=r.getInt(8); p.stage=r.getInt(9);
        p.cleared=r.getInt(10); p.progress={r.getInt(11),r.getInt(17),r.getInt(18)}; p.wins=r.getInt(12); p.runs=r.getInt(13);
        p.high=r.getInt(14); p.started=r.getInt64(15); p.played=r.getInt64(16);
    });
    check(found && p.talents.size()==9 && p.talents.find_first_not_of("012345")==string::npos,500);
    read(db,"SELECT entry_id,sku FROM bh_order WHERE owner_id=?",{id},[&](Row& r){
        h.orders.push_back({id,col(r,1),r.getInt(2)});
    });
    livegames::HunterOnlineModel ext{id,p.hero,p.stage,p.cleared,"[]",0};
    read(db,"SELECT hero,stage,cleared,extra_records,match_revision FROM bh_online WHERE owner_id=? FOR UPDATE",{id},[&](Row& r){
        ext.hero=r.getInt(1);ext.stage=r.getInt(2);ext.cleared=r.getInt(3);ext.extra=col(r,4);ext.matchRevision=r.getInt(5);
    });
    const bool modern=cmd.release>=0;
    const bool closing=a=="finish";
    int version=closing?ext.matchRevision:ops::current(db,"bug_hunter");
    if(closing && cmd.rev!=p.rev){
        check(!cmd.ticket.empty() && cmd.client>=8 && cmd.rev==p.rev-1,409);
        const auto stored=one(db,"SELECT payload FROM bh_season WHERE owner_id=?",{id});
        check(!stored.empty(),409);
        auto saved=livegames::parse(stored);
        check(saved["last"].asString()==cmd.ticket && saved["release"].asInt()==cmd.release,409);
        check(ops::current(db,"bug_hunter")==cmd.release,409);
        auto retry=c;retry.hunter.action="load";
        h=HunterResult{};hunter(db,retry,out);
        const auto& receipt=saved["receipt"];
        h.earnedGold=receipt[0].asInt();h.earnedChips=receipt[1].asInt();h.earnedXp=receipt[2].asInt();h.score=receipt[3].asInt();
        return;
    }
    if(modern)check(cmd.release==version,428);
    if(a=="buy" || a=="start")ops::checkHead(db,"bug_hunter",version);
    if(closing && !modern)check(!ext.matchRevision,409);
    const auto snapshot=ops::release(db,"bug_hunter",version);
    const auto data=version?livegames::effective(snapshot):Json::Value();
    const bool live=modern && version;
    const bool season=data["season"].asInt()==8;
    if(season)check(modern,426);
    else check(one(db,"SELECT banned FROM bh_season WHERE owner_id=?",{id})!="1",403);
    if(live)check(cmd.client>=data["minClient"].asInt(),426);
    const int chapters=live?int(data["stages"].size()):3;
    const int heroes=live?int(data["heroes"].size()):3;
    const int products=live?int(data["goods"].size()):3;
    for(int i=1;i<=products;++i){
        if(!version)h.products.push_back({i,hunterPrices[i],hunterItems[i],true});
        else {
            const auto& row=data["goods"][i-1];
            h.products.push_back({i,row["price"].asInt(),row["name"].asString(),row["active"].asBool()});
        }
    }
    auto extra=livegames::parse(ext.extra);
    if(live){
        p.hero=ext.hero<heroes?ext.hero:0;
        p.cleared=(std::min)(chapters,(std::max)(p.cleared,ext.cleared));
        p.stage=ext.stage<=chapters?ext.stage:1;
        for(int i=3;i<chapters;++i)p.progress.push_back(extra[i-3].asInt());
        read(db,"SELECT entry_id,sku FROM game_purchase WHERE game='bug_hunter' AND owner_id=?",{id},[&](Row& r){
            if(r.getInt(2)<=products)h.orders.push_back({id,col(r,1),r.getInt(2)});
        });
    }
    const auto now=clockMs(db);
    auto s=season?season8::load(db,h,now):Json::Value();
    const bool companion=season && data["companion"].asInt()==1;
    if(companion && p.cleared>=1 && !s["pet"].asInt())s["pet"]=1;
    if(season && p.cleared>=3)h.orders.push_back({id,"",5});
    // Rollback can hide the selected chapter. Preserve all higher records.
    if(season && ext.stage>chapters){s["tier"]=0;s["mode"]=0;}
    const int mode=season?s["mode"].asInt():0;
    const int tier=season?s["tier"].asInt():0;
    auto heroSku=[&](int i){return live?data["heroes"][i]["sku"].asInt():i;};
    auto owns=[&](int sku) {
        for(const auto& o:h.orders) if(o.sku==sku) return true;
        return sku==0;
    };
    const int v=cmd.value;
    bool mutate=false;
    if(season && a=="world" && cmd.mode){
        read(db,"SELECT COALESCE(NULLIF(u.nickName,''),'Player'),MAX(r.score),r.owner_id FROM bh_run r "
            "JOIN login l ON l.id=r.owner_id LEFT JOIN userinfo u ON l.userAccount=u.userName "
            "JOIN bh_season b ON b.owner_id=r.owner_id WHERE b.banned=0 AND l.isBan=0 AND r.mode=? AND (?=2 OR r.day_key=?) "
            "AND NOT EXISTS(SELECT 1 FROM userBlock x WHERE (x.blockerUserName=? AND x.blockedUserName=l.userAccount) "
            "OR (x.blockedUserName=? AND x.blockerUserName=l.userAccount)) "
            "GROUP BY r.owner_id,u.nickName ORDER BY MAX(r.score) DESC,r.owner_id LIMIT 100",
            {to_string(cmd.mode),to_string(cmd.mode),to_string(s["day"].asInt()),c.actor,c.actor},[&](Row& r){
                h.ranks.push_back({col(r,1),0,0,0,r.getInt(2),0,col(r,3)==id,0});
            });
    }else if(a=="friends" || a=="world") {
        const bool friends=a=="friends";
        string query="SELECT COALESCE(NULLIF(u.nickName,''),'Player'),p.hero,p.lv,p.cleared,p.high_score,"
                     "p.wins,p.owner_id,p.played_ms,COALESCE(x.hero,p.hero),COALESCE(x.cleared,p.cleared),COALESCE(JSON_EXTRACT(bs.payload,'$.level'),0) FROM bh_player p JOIN login l ON l.id=p.owner_id LEFT JOIN bh_online x ON x.owner_id=p.owner_id "
                     "LEFT JOIN bh_season bs ON bs.owner_id=p.owner_id LEFT JOIN userinfo u ON u.userName=l.userAccount WHERE COALESCE(bs.banned,0)=0 AND l.isBan=0 AND "
                     "NOT EXISTS(SELECT 1 FROM userBlock b WHERE (b.blockerUserName=? AND b.blockedUserName=l.userAccount)"
                     " OR (b.blockedUserName=? AND b.blockerUserName=l.userAccount)) ";
        Args args{c.actor,c.actor};
        if(friends) {
            query+="AND (p.owner_id=? OR EXISTS(SELECT 1 FROM friendrelation f WHERE f.status=1 AND "
                   "((f.fromUserId=? AND f.toUserId=l.userAccount) OR (f.toUserId=? AND f.fromUserId=l.userAccount)))) ";
            args.insert(args.end(),{id,c.actor,c.actor});
        } else query+="AND p.high_score>0 ";
        read(db,query+"ORDER BY p.high_score DESC,p.owner_id LIMIT 100",args,[&](Row& r){
            int hero=live && r.getInt(9)<heroes?r.getInt(9):r.getInt(2);
            int done=live?(std::min)(chapters,(std::max)(r.getInt(4),r.getInt(10))):r.getInt(4);
            h.ranks.push_back({col(r,1),hero,(std::max)(r.getInt(3),r.getInt(11)),done,r.getInt(5),r.getInt(6),
                               col(r,7)==id,friends?r.getInt64(8):0});
        });
    } else if(a=="buy") {
        check(v>=1 && v<=products && !(season && v==5),409);
        const auto& product=h.products.at(v-1);
        const string previous=one(db,"SELECT COALESCE(o.sku,x.sku) FROM point_entry e LEFT JOIN bh_order o ON o.entry_id=e.id "
            "LEFT JOIN game_purchase x ON x.game='bug_hunter' AND x.entry_id=e.id WHERE e.owner_id=? AND e.request_key=?",{id,c.key});
        if(!previous.empty()) check(previous==to_string(v),409);
        else {
            check(cmd.rev==p.rev && !owns(v) && product.active && c.amount==product.price,409);
            // Only the signed live catalog defines grants. Covered by the same
            // wallet lock, unique purchase and profile revision as the debit.
            if(live && data["goods"][v-1]["kind"]=="supply"){
                const auto& grant=data["goods"][v-1];
                const int parts=s["parts"].asInt();
                check(season && cmd.client>=12 && p.gold<2000000000-grant["gold"].asInt() &&
                      p.chips<2000000000-grant["chips"].asInt() && parts>=0 &&
                      parts<2000000000-grant["parts"].asInt(),409);
                p.gold+=grant["gold"].asInt();
                p.chips+=grant["chips"].asInt();
                s["parts"]=parts+grant["parts"].asInt();
            }
            post(db,id,"deduct",-product.price,"",c.key,string(u8"消灭 BUG · ")+product.name,now);
            string entry=one(db,"SELECT LAST_INSERT_ID()");
            if(v>3){
                check(write(db,"INSERT INTO game_purchase(game,owner_id,sku,entry_id) VALUES('bug_hunter',?,?,?)",{id,to_string(v),entry})==1,500);
            }else check(write(db,"INSERT INTO bh_order(owner_id,sku,entry_id) VALUES(?,?,?)",{id,to_string(v),entry})==1,500);
            h.orders.push_back({id,entry,v});
            mutate=true;
        }
    } else if(a!="load") {
        check(cmd.rev==p.rev,409);
        mutate=true;
        if(a=="hero") { check(v>=0 && v<heroes && owns(heroSku(v))); p.hero=v; }
        else if(a=="route") p.route=(p.route+1)%5;
        else if(a=="stage") { check(v>=1 && v<=chapters && v<=p.cleared+1,412);
            if(season){
                check(!cmd.mode || (v==1 && !cmd.tier),412);
                check(!cmd.tier || s["best"][season8::key(v,cmd.tier-1)].asInt()==100,412);
                s["tier"]=cmd.tier;s["mode"]=cmd.mode;
            }
            p.stage=v; }
        else if(a=="reset"){
            if(!season){
                int used=0;
                for(char x:p.talents)used+=x-'0';
                check(used<=22,426);
            }
            p.talents="000000000";
        }
        else if(a=="invest") {
            int left=p.level+2;
            for(char x:p.talents) left-=x-'0';
            check(v>=0 && v<9 && left>0 && p.talents[v]<(v<3?'5':'3') &&
                  (v<3 || p.talents[(v-3)/2]>='2'),412);
            ++p.talents[v];
        } else if(a=="upgrade") {
            static const int cost[]={0,100,150,220,300,400,530,660,800,1000,1150,1300,1460,1630,1810,2000,2210,2440,2700,3000};
            int chips=p.level==10?6:0, xp=20+12*p.level;
            int gold=p.level>=20?3000+(p.level-19)*200:cost[p.level];
            check(p.level>=1 && p.level<(season?50:20) && p.gold>=gold && p.chips>=chips && p.xp>=xp,412);
            p.gold-=gold; p.chips-=chips; p.xp-=xp; ++p.level;
        } else if(a=="start") {
            check(owns(heroSku(p.hero)) && p.stage<=p.cleared+1,412);
            if(season){
                check(!tier || s["best"][season8::key(p.stage,tier-1)].asInt()==100,412);
                check(!mode || (p.stage==1 && !tier),412);
                if(companion && !mode && s["best"][season8::key(p.stage,tier)].asInt()!=100){
                    int forge=0;
                    for(const auto& e:s["bag"])if(e["on"].asBool())forge+=e["plus"].asInt();
                    check(forge>=data["stages"][p.stage-1]["forge"].asInt(),412);
                }
                s["ticket"]=one(db,"SELECT HEX(RANDOM_BYTES(16))");
                s["release"]=version;s["seed"]=s["day"];s["last"]="";
            }
        } else if(a=="finish") {
            // One timed ticket per revision. Never accept client inventory, XP or scores.
            const int t=cmd.seconds,k=cmd.kills;
            const int pace=live?data["stages"][p.stage-1]["pace"].asInt():100;
            if(season)check(!cmd.ticket.empty() && s["ticket"].asString()==cmd.ticket,409);
            const int killLimit=(t+(std::max)(0,t-10)+2*(std::max)(0,t-70))*100/pace;
            check(p.started>0 && now>=p.started && now-p.started<=7200000 &&
                  t>=0 && t<=7200 && t*1000LL<=now-p.started+1200 && k>=0 && k<=(season?(std::min)(mode==2?30000:120000/pace,killLimit*(mode==2?5:tier+3)/3):(std::min)(62000/pace,killLimit)),412);
            const bool won=cmd.progress==100;
            const int duration=companion && !mode?data["stages"][p.stage-1]["duration"].asInt():180;
            const auto reached=[&](int base){return t>=(base*duration+179)/180;};
            // The client reports whole seconds, so allow the rounding interval.
            if(mode==1)check(t<=181 && cmd.progress==(t>=180?100:80*t/180),412);
            else if(mode==2)check(cmd.progress==(std::min)(80,80*t/180),412);
            else check(t<duration ? (cmd.progress>=80*t/duration && cmd.progress<=80*(t+1)/duration)
                        : (cmd.progress>=80 && cmd.progress<=100),412);
            check(!won || (k>=(season?15:1) && t>=(mode?180:duration+(season?3:1))),412);
            if(companion && !mode && won && data["stages"][p.stage-1]["mechanic"].asInt()==10)
                check(t<=duration+75,412);
            // Rewards are bounded by the actual wave schedule in run_mods.gd.
            const int available[]={int(reached(11))+int(reached(54)),int(reached(54))+int(reached(73))+int(reached(120)),
                                   int(reached(120))+int(reached(168)),int(reached(168)),int(reached(73)),
                                   int(reached(30))+int(reached(101))+int(reached(147))};
            static constexpr int coins[]={14,19,32,60,24,39};
            const int elites=cmd.elites;
            check(elites<=int(reached(48))+int(reached(95))+int(reached(153)) && k>=elites+int(won),412);
            const int reward=live?data["stages"][p.stage-1]["bonus"].asInt():300;
            h.earnedGold=(k+2)/3+18*elites+(won?reward:0);
            for(int i=0;i<6;++i) {
                check(cmd.drops[i]<=available[i],412);
                h.earnedGold+=cmd.drops[i]*coins[i];
            }
            h.earnedXp=(k+10*elites)*(p.level>=5?12:11)/10+(won?100:0);
            h.earnedChips=2*elites+cmd.drops[2]+2*cmd.drops[3]+cmd.drops[5]+(won?4:0);
            h.score=(k*100+cmd.progress*50+(won?2000:0))*p.stage;
            if(companion)season8::feed(s,p.stage,cmd,won);
            if(season)season8::settle(db,s,h,cmd,data["stages"][p.stage-1],now);
            check(p.gold<2000000000 && p.xp<2000000000 && p.chips<2000000000 && p.runs<2000000000,409);
            p.gold+=h.earnedGold; p.xp+=h.earnedXp; p.chips+=h.earnedChips;
            if(!mode){
                p.high=(std::max)(p.high,h.score);
                auto& best=p.progress.at(p.stage-1);
                best=(std::max)(best,cmd.progress);
                if(won) { ++p.wins; p.cleared=(std::max)(p.cleared,p.stage); }
            }
            if(season && won && p.stage==3 && !owns(5))h.orders.push_back({id,"",5});
            ++p.runs; p.played=now;
        } else if(companion && a=="pet"){
            const int level=s["pet"].asInt();
            check(level>=1 && level<20 && v==level,412);
            const int food=2+level,gold=100+75*level;
            check(s["food"].asInt()>=food && p.gold>=gold,412);
            p.gold-=gold;s["food"]=s["food"].asInt()-food;s["pet"]=level+1;
        } else if(season && a=="wear"){
            check(v>=3 && v<=products && owns(v) && data["goods"][v-1]["kind"]=="trail",412);
            auto slot=data["goods"][v-1].get("slot","trail").asString();
            const int current=s["wear"].get(slot,slot=="trail" && owns(3)?3:0).asInt();
            s["wear"][slot]=current==v?0:v;
        } else if(season){
            if(!(companion && cmd.client>=10 && season8::growth(db,s,p,a,v)))
                season8::action(db,s,p,a,v,chapters);
        } else throw 400;
    }
    if(season){
        s["level"]=p.level;
        if(mutate && a!="start")s["ticket"]="";
        if(companion && cmd.client>=10)s["lab93"]=true;
        h.season.payload=livegames::compact(s);
        s.removeMember("lab93");
        if(mutate){
            s.removeMember("mail");
            write(db,"INSERT INTO bh_season(owner_id,payload) VALUES(?,?) ON DUPLICATE KEY UPDATE payload=VALUES(payload)",
                {id,livegames::compact(s)});
        }
    }
    if(mutate) {
        p.started=a=="start"?now:0;
        check(p.rev<2147483647,409);
        ++p.rev;
        if(a=="hero"||a=="start")ext.hero=p.hero;
        if(a=="stage"||a=="start")ext.stage=p.stage;
        ext.cleared=(std::max)(p.cleared,ext.cleared);
        if(closing)for(int i=3;i<chapters;++i)extra[i-3]=p.progress[i];
        const Args fields={id,to_string(ext.hero),to_string(ext.stage),to_string(ext.cleared),
                          livegames::compact(extra),to_string(a=="start" && live?version:0)};
        write(db,"INSERT INTO bh_online(owner_id,hero,stage,cleared,extra_records,match_revision) VALUES(?,?,?,?,?,?) "
                 "ON DUPLICATE KEY UPDATE hero=VALUES(hero),stage=VALUES(stage),cleared=VALUES(cleared),"
                 "extra_records=VALUES(extra_records),match_revision=VALUES(match_revision)",fields);
        check(write(db,"UPDATE bh_player SET revision=?,lv=?,gold=?,xp=?,chips=?,talents=?,hero=?,route=?,stage=?,"
                       "cleared=?,progress=?,lava_progress=?,gate_progress=?,wins=?,runs=?,high_score=?,started_ms=?,played_ms=? WHERE owner_id=?",
            {to_string(p.rev),to_string((std::min)(20,p.level)),to_string(p.gold),to_string(p.xp),to_string(p.chips),p.talents,
             to_string(p.hero<3?p.hero:0),to_string(p.route),to_string(p.stage<=3?p.stage:1),to_string((std::min)(3,p.cleared)),to_string(p.progress[0]),to_string(p.progress[1]),to_string(p.progress[2]),
             to_string(p.wins),to_string(p.runs),to_string(p.high),to_string(p.started),to_string(p.played),id})==1,500);
    }
    if(!season){
        int remaining=p.level+2;
        for(auto& t:p.talents){
            int rank=(std::min)(remaining,t-'0');
            remaining-=rank;t=char('0'+rank);
        }
    }
    const auto balance=one(db,"SELECT balance FROM point_wallet WHERE owner_id=?",{id});
    out.wallet.balance=balance.empty()?0:std::stoll(balance);
}
