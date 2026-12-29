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
    auto owns=[&](int sku) {
        for(const auto& o:h.orders) if(o.sku==sku) return true;
        return sku==0;
    };
    const int v=cmd.value;
    const auto now=clockMs(db);
    bool mutate=false;
    if(a=="friends" || a=="world") {
        const bool friends=a=="friends";
        string query="SELECT COALESCE(NULLIF(u.nickName,''),'Player'),p.hero,p.lv,p.cleared,p.high_score,"
                     "p.wins,p.owner_id,p.played_ms FROM bh_player p JOIN login l ON l.id=p.owner_id "
                     "LEFT JOIN userinfo u ON u.userName=l.userAccount WHERE l.isBan=0 AND "
                     "NOT EXISTS(SELECT 1 FROM userBlock b WHERE (b.blockerUserName=? AND b.blockedUserName=l.userAccount)"
                     " OR (b.blockedUserName=? AND b.blockerUserName=l.userAccount)) ";
        Args args{c.actor,c.actor};
        if(friends) {
            query+="AND (p.owner_id=? OR EXISTS(SELECT 1 FROM friendrelation f WHERE f.status=1 AND "
                   "((f.fromUserId=? AND f.toUserId=l.userAccount) OR (f.toUserId=? AND f.fromUserId=l.userAccount)))) ";
            args.insert(args.end(),{id,c.actor,c.actor});
        } else query+="AND p.high_score>0 ";
        read(db,query+"ORDER BY p.high_score DESC,p.owner_id LIMIT 100",args,[&](Row& r){
            h.ranks.push_back({col(r,1),r.getInt(2),r.getInt(3),r.getInt(4),r.getInt(5),r.getInt(6),
                               col(r,7)==id,friends?r.getInt64(8):0});
        });
    } else if(a=="buy") {
        check(v>=1 && v<=3 && c.amount==hunterPrices[v],409);
        const string previous=one(db,"SELECT o.sku FROM point_entry e JOIN bh_order o ON o.entry_id=e.id "
            "WHERE e.owner_id=? AND e.request_key=?",{id,c.key});
        if(!previous.empty()) check(previous==to_string(v),409);
        else {
            check(cmd.rev==p.rev && !owns(v),409);
            post(db,id,"deduct",-hunterPrices[v],"",c.key,string(u8"消灭 BUG · ")+hunterItems[v],now);
            string entry=one(db,"SELECT LAST_INSERT_ID()");
            check(write(db,"INSERT INTO bh_order(owner_id,sku,entry_id) VALUES(?,?,?)",{id,to_string(v),entry})==1,500);
            h.orders.push_back({id,entry,v});
            mutate=true;
        }
    } else if(a!="load") {
        check(cmd.rev==p.rev,409);
        mutate=true;
        if(a=="hero") { check(v>=0 && v<3 && owns(v)); p.hero=v; }
        else if(a=="route") p.route=(p.route+1)%5;
        else if(a=="stage") { check(v>=1 && v<=3 && v<=p.cleared+1,412); p.stage=v; }
        else if(a=="reset") p.talents="000000000";
        else if(a=="invest") {
            int left=p.level+2;
            for(char x:p.talents) left-=x-'0';
            check(v>=0 && v<9 && left>0 && p.talents[v]<(v<3?'5':'3') &&
                  (v<3 || p.talents[(v-3)/2]>='2'),412);
            ++p.talents[v];
        } else if(a=="upgrade") {
            static const int cost[]={0,100,150,220,300,400,530,660,800,1000,1150,1300,1460,1630,1810,2000,2210,2440,2700,3000};
            int chips=p.level==10?6:0, xp=20+12*p.level;
            check(p.level>=1 && p.level<20 && p.gold>=cost[p.level] && p.chips>=chips && p.xp>=xp,412);
            p.gold-=cost[p.level]; p.chips-=chips; p.xp-=xp; ++p.level;
        } else if(a=="start") {
            check(owns(p.hero) && p.stage<=p.cleared+1,412);
        } else if(a=="finish") {
            // One timed ticket per revision. Never accept client inventory, XP or scores.
            const int t=cmd.seconds,k=cmd.kills;
            check(p.started>0 && now>=p.started && now-p.started<=7200000 &&
                  t>=0 && t<=7200 && t*1000LL<=now-p.started+1200 && k>=0 && k<=(std::min)(620,t+(std::max)(0,t-10)+2*(std::max)(0,t-70)),412);
            const bool won=cmd.progress==100;
            // The client reports whole seconds, so allow the rounding interval.
            check(t<180 ? (cmd.progress>=80*t/180 && cmd.progress<=80*(t+1)/180)
                        : (cmd.progress>=80 && cmd.progress<=100),412);
            check(!won || (k>=1 && t>=181),412);
            // Rewards are bounded by the actual wave schedule in run_mods.gd.
            const int available[]={int(t>=11)+int(t>=54),int(t>=54)+int(t>=73)+int(t>=120),
                                   int(t>=120)+int(t>=168),int(t>=168),int(t>=73),
                                   int(t>=30)+int(t>=101)+int(t>=147)};
            static constexpr int coins[]={14,19,32,60,24,39};
            const int elites=cmd.elites;
            check(elites<=int(t>=48)+int(t>=95)+int(t>=153) && k>=elites+int(won),412);
            h.earnedGold=(k+2)/3+18*elites+(won?300:0);
            for(int i=0;i<6;++i) {
                check(cmd.drops[i]<=available[i],412);
                h.earnedGold+=cmd.drops[i]*coins[i];
            }
            h.earnedXp=(k+10*elites)*(p.level>=5?12:11)/10+(won?100:0);
            h.earnedChips=2*elites+cmd.drops[2]+2*cmd.drops[3]+cmd.drops[5]+(won?4:0);
            h.score=(k*100+cmd.progress*50+(won?2000:0))*p.stage;
            check(p.gold<2000000000 && p.xp<2000000000 && p.chips<2000000000 && p.runs<2000000000,409);
            p.gold+=h.earnedGold; p.xp+=h.earnedXp; p.chips+=h.earnedChips;
            p.high=(std::max)(p.high,h.score);
            auto& best=p.progress.at(p.stage-1);
            best=(std::max)(best,cmd.progress);
            if(won) { ++p.wins; p.cleared=(std::max)(p.cleared,p.stage); }
            ++p.runs; p.played=now;
        } else throw 400;
    }
    if(mutate) {
        p.started=a=="start"?now:0;
        check(p.rev<2147483647,409);
        ++p.rev;
        check(write(db,"UPDATE bh_player SET revision=?,lv=?,gold=?,xp=?,chips=?,talents=?,hero=?,route=?,stage=?,"
                       "cleared=?,progress=?,lava_progress=?,gate_progress=?,wins=?,runs=?,high_score=?,started_ms=?,played_ms=? WHERE owner_id=?",
            {to_string(p.rev),to_string(p.level),to_string(p.gold),to_string(p.xp),to_string(p.chips),p.talents,
             to_string(p.hero),to_string(p.route),to_string(p.stage),to_string(p.cleared),to_string(p.progress[0]),to_string(p.progress[1]),to_string(p.progress[2]),
             to_string(p.wins),to_string(p.runs),to_string(p.high),to_string(p.started),to_string(p.played),id})==1,500);
    }
    const auto balance=one(db,"SELECT balance FROM point_wallet WHERE owner_id=?",{id});
    out.wallet.balance=balance.empty()?0:std::stoll(balance);
}
