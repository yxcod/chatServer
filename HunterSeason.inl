// Called only with the wallet and player locked. Never merge client inventory.
namespace season8 {
using Json::Value;
string key(int stage,int tier){return to_string(stage)+"-"+to_string(tier);}
Value load(Db& db,HunterResult& h,Number now){
    auto& p=h.player;
    auto& model=h.season;
    model.owner=p.owner;
    read(db,"SELECT payload,banned FROM bh_season WHERE owner_id=? FOR UPDATE",{p.owner},[&](Row& r){
        model.payload=col(r,1);model.banned=r.getInt(2);
    });
    check(!model.banned,403);
    Value s=model.payload.empty()?Value(Json::objectValue):livegames::parse(model.payload);
    p.level=(std::max)(p.level,s["level"].asInt());
    if(!s.isMember("bag"))s["bag"]=Value(Json::arrayValue);
    for(int i=1;i<=p.cleared;++i)s["best"][key(i,0)]=100;
    int day=int((now/1000+28800)/86400), week=(day+3)/7;
    if(s["day"].asInt()!=day){s["day"]=day;s["daily"]=0;s["task"]=false;}
    if(s["week"].asInt()!=week){s["week"]=week;s["weekly"]=0;s["prize"]=false;}
    s["mail"]=Value(Json::arrayValue);
    read(db,"SELECT m.id,m.title,m.gold FROM bh_mail m LEFT JOIN bh_claim c ON c.mail_id=m.id AND c.owner_id=? "
            "WHERE c.mail_id IS NULL AND m.recipient IN (0,?) AND m.created_ms>=? ORDER BY m.id LIMIT 50",
            {p.owner,p.owner,to_string(now-2592000000LL)},[&](Row& r){
        HunterMailModel mail{r.getInt(1),"",col(r,2),r.getInt(3),"",0,""};
        Value m;m["id"]=mail.id;m["title"]=mail.title;m["gold"]=mail.gold;s["mail"].append(m);
    });
    return s;
}
int power(const Value& item){return item["quality"].asInt()*5+item["plus"].asInt();}
void grant(Value& s,int slot,int quality,int affix){
    if(s["bag"].size()>=120){
        s["parts"]=s["parts"].asInt()+quality*2+2;
        s["overflow"]=s["overflow"].asInt()+1;return;
    }
    Value item;
    check(s["seq"].asInt()<2000000000,409);
    item["id"]=s["seq"]=s["seq"].asInt()+1;
    item["slot"]=slot;item["quality"]=quality;item["plus"]=0;item["affix"]=affix;
    item["lock"]=false;item["on"]=false;
    s["bag"].append(item);s["loot"].append(item);
}
int randomByte(Db& db){return std::stoi(one(db,"SELECT ORD(RANDOM_BYTES(1))"));}
// This path is called after the existing wallet, player and season row locks.
bool growth(Db& db,Value& s,HunterPlayerModel& p,const string& a,int v) {
    auto& bag=s["bag"];
    if(a=="partner"){
        const int gate[]={1,2,4,6};
        check(v>=0 && v<4 && p.cleared>=gate[v] && s["pet"].asInt()>0,412);
        s["partner"]=v;
    }else if(a=="ascend"){
        int rank=s["stars"].asInt();
        check(rank>=0 && rank<3 && v==rank && s["pet"].asInt()>=5*(rank+1),412);
        const int food=10*(rank+1),gold=500*(rank+1);
        check(s["food"].asInt()>=food && p.gold>=gold,412);
        s["food"]=s["food"].asInt()-food;p.gold-=gold;s["stars"]=rank+1;
    }else if(a=="specialize"){
        check(v>=0 && v<3 && p.level>=3,412);
        s["specs"][to_string(p.hero)]=v+1;
    }else if(a=="reroll"){
        check(v>0 && s["parts"].asInt()>=8,412);
        bool found=false;
        for(auto& item:bag)if(item["id"].asInt()==v){
            check(!item["lock"].asBool(),412);
            item["affix"]=(item["affix"].asInt()+1+randomByte(db)%3)%4;
            found=true;break;
        }
        check(found,412);
        s["parts"]=s["parts"].asInt()-8;
    }else if(a=="presetSave" || a=="presetLoad"){
        check(v>=0 && v<3,412);
        auto& preset=s["presets"][to_string(v)];
        if(a=="presetSave"){
            Value ids(Json::arrayValue);
            for(const auto& item:bag)if(item["on"].asBool())ids.append(item["id"]);
            check(ids.size()>0 && ids.size()<=6,412);
            preset=ids;
        }else{
            check(preset.isArray() && preset.size()>0 && preset.size()<=6,412);
            unsigned found=0;
            for(auto& item:bag){
                bool wear=false;
                for(const auto& n:preset)if(item["id"]==n){wear=true;break;}
                if(wear)++found;
                item["on"]=wear;
            }
            check(found==preset.size(),412);
        }
    }else return false;
    return true;
}
void action(Db& db,Value& s,HunterPlayerModel& p,const string& a,int v,int chapters){
    auto& bag=s["bag"];
    int parts=s["parts"].asInt();
    if(a=="claim"){
        if(v==0){
            check(s["stamp"]!=s["day"],412);s["stamp"]=s["day"];
            int n=s["count"].asInt()%7+1;s["count"]=n;p.gold+=100*n;p.chips+=n;
        }else if(v==1){
            check(!s["task"].asBool() && s["daily"].asInt()>=1,412);
            s["task"]=true;p.gold+=250;parts+=12;
        }else if(v==2){
            check(!s["prize"].asBool() && s["weekly"].asInt()>=5,412);
            s["prize"]=true;parts+=60;p.chips+=30;
        }else{
            check(v==3 && p.cleared>=3 && !s["medal"].asBool(),412);
            s["medal"]=true;parts+=50;p.gold+=1500;
        }
    }else if(a=="mail"){
        bool ok=false;
        for(auto& m:s["mail"])if(m["id"].asInt()==v){
            HunterClaimModel claim{p.owner,v};
            check(write(db,"INSERT INTO bh_claim(owner_id,mail_id) VALUES(?,?)",{claim.owner,to_string(claim.mail)})==1,409);
            p.gold+=m["gold"].asInt();ok=true;
        }
        check(ok,412);
        Value remain(Json::arrayValue);
        for(auto& m:s["mail"])if(m["id"].asInt()!=v)remain.append(m);
        s["mail"]=remain;
    }else if(a=="master"){
        check(v>=1 && v<=chapters,400);
        auto& count=s["mats"][to_string(v)];
        auto& level=s["master"][to_string(v)];
        check(count.asInt()>=10 && level.asInt()<10,412);
        count=count.asInt()-10;level=level.asInt()+1;
    }else if(a=="salvage" || a=="merge"){
        check(v>=0 && v<5 && (a=="merge" || v<=2),400);
        Value keep(Json::arrayValue);
        int n=0,slot=0;
        for(auto& item:bag){
            int quality=item["quality"].asInt();
            if(!item["lock"].asBool() && !item["on"].asBool() &&
               (a=="merge"?(quality==v && n<3):quality<=v)){
                if(!n)slot=item["slot"].asInt();
                ++n;
                if(a=="salvage")parts+=2+2*quality+item["plus"].asInt()*2;
            }else keep.append(item);
        }
        check(n>0 && (a!="merge"||n==3),412);
        bag=keep;
        if(a=="merge"){s["loot"]=Value(Json::arrayValue);grant(s,slot,v+1,randomByte(db)%4);}
    }else if(a=="best"){
        for(int i=0;i<6;++i){
            Value* best=nullptr;
            for(auto& item:bag)if(item["slot"].asInt()==i){
                item["on"]=false;
                if(!best||power(item)>power(*best))best=&item;
            }
            if(best)(*best)["on"]=true;
        }
    }else{
        bool found=false;
        for(auto& item:bag)if(item["id"].asInt()==v){
            found=true;
            if(a=="lock")item["lock"]=!item["lock"].asBool();
            else if(a=="equip"){
                bool on=!item["on"].asBool();
                for(auto& other:bag)if(other["slot"]==item["slot"])other["on"]=false;
                item["on"]=on;
            }else if(a=="forge"){
                int n=item["plus"].asInt();check(n<15 && parts>=4+n*2,412);
                parts-=4+n*2;item["plus"]=n+1;
            }else throw 400;
        }
        check(found,412);
    }
    check(p.gold<2000000000 && p.chips<2000000000,409);
    s["parts"]=parts;
}
// A single timed ticket funds the companion and the ordinary loot together.
void feed(Value& s,int stage,const HunterCommand& cmd,bool won){
    const bool campaign=!s["mode"].asInt();
    const bool unlocked=campaign && won && stage==1 && !s["pet"].asInt();
    s["hatched"]=unlocked;
    if(unlocked)s["pet"]=1;
    const int earned=cmd.elites+(won?2+s["tier"].asInt():0)
        +(std::min)(4,(std::min)(cmd.seconds/60,cmd.kills/25));
    const int food=s["food"].asInt();
    check(food>=0 && food<2000000000,409);
    s["food"]=food+earned;s["fed"]=earned;
    if(campaign && won){
        auto& best=s["times"][key(stage,s["tier"].asInt())];
        if(!best.asInt() || cmd.seconds<best.asInt())best=cmd.seconds;
    }
}
void settle(Db& db,Value& s,HunterResult& h,const HunterCommand& cmd,const Value& stage,Number now){
    auto& p=h.player;
    int tier=s["tier"].asInt(),mode=s["mode"].asInt();
    bool won=cmd.progress==100;
    auto& best=s["best"][key(p.stage,tier)];
    bool first=!mode && won && best.asInt()<100;
    if(!mode)best=(std::max)(best.asInt(),cmd.progress);
    int mult=1+tier;
    h.earnedGold=h.earnedGold*mult+(first?500*mult:0);
    h.earnedXp*=mult;h.earnedChips*=mult;
    h.score=mode?cmd.seconds*50+cmd.kills*100:h.score*mult;
    s["loot"]=Value(Json::arrayValue);s["overflow"]=0;
    int rolls=cmd.elites+cmd.drops[2]+cmd.drops[3]+(won?(1<<tier):0)+(mode==2?(std::min)(12,cmd.seconds/60):0);
    auto& mat=s["mats"][to_string(p.stage)];
    mat=mat.asInt()+rolls*mult;
    if(cmd.seconds>=60 && cmd.kills>0){
        s["daily"]=s["daily"].asInt()+1;s["weekly"]=s["weekly"].asInt()+1;
    }
    const int thresholds[][5]={{130,210,247,254,256},{52,139,211,247,255},{0,44,128,211,245}};
    for(int i=0;i<rolls;++i){
        int r=randomByte(db),q=0;
        while(q<5 && r>=thresholds[tier][q])++q;
        int slot=stage["slot"].asInt();
        if(slot==6 || (i && randomByte(db)<92))slot=randomByte(db)%6;
        grant(s,slot,q,randomByte(db)%4);
    }
    HunterRunModel r{cmd.ticket,p.owner,p.stage,tier,mode,h.score,cmd.kills,cmd.seconds,cmd.progress,s["seed"].asInt(),now};
    check(write(db,"INSERT INTO bh_run(ticket,owner_id,stage,tier,mode,score,kills,seconds_played,progress,day_key,created_ms) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?)",{r.ticket,r.owner,to_string(r.stage),to_string(r.tier),to_string(r.mode),to_string(r.score),
        to_string(r.kills),to_string(r.seconds),to_string(r.progress),to_string(r.day),to_string(r.created)})==1,409);
    s["shareHero"]=p.hero;
    s["shareAt"]=Json::Int64(now);
    s["last"]=cmd.ticket;
    s["receipt"]=Value(Json::arrayValue);
    for(int n:{h.earnedGold,h.earnedChips,h.earnedXp,h.score})s["receipt"].append(n);
}
}
