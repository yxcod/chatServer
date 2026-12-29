namespace ops {
using namespace livegames;
int current(Db& db,const string& game,bool lock=false) {
    auto id=one(db,string("SELECT head FROM game_channel WHERE game=?")+(lock?" FOR UPDATE":""),{game});
    return id.empty()?0:std::stoi(id);
}
// Concurrent buyers share this lock. Publication waits for these transactions.
void checkHead(Db& db,const string& game,int expected){
    const auto head=one(db,"SELECT head FROM game_channel WHERE game=? FOR SHARE",{game});
    need((head.empty()?0:std::stoi(head))==expected,428);
}
ReleaseModel release(Db& db,const string& game,int revision){
    ReleaseModel m;
    if(!revision)return m;
    read(db,"SELECT folder,manifest,signature,tuning,actor,reason,created_ms FROM game_release WHERE game=? AND revision=?",
        {game,to_string(revision)},[&](Row& r){
        m.game=game;m.revision=revision;m.folder=col(r,1);m.manifest=col(r,2);m.signature=col(r,3);
        m.tuning=col(r,4);m.actor=col(r,5);m.reason=col(r,6);m.created=r.getInt64(7);
    });
    need(m.revision!=0,404);return m;
}
}
