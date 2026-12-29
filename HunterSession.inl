// Included with the same transactional SQL adapter as game operations.
namespace gameauth {
using namespace livegames;
void save(Db& db,const string& account,std::uint64_t version,const string& token){
    const auto id=one(db,"SELECT id FROM login WHERE userAccount=? AND isBan=0 AND sessionVersion=? FOR SHARE",
        {account,to_string(version)});
    need(!id.empty(),403);
    points::HunterSessionModel s{id,digest(token),version,clockMs(db)+86400000};
    write(db,"INSERT INTO bh_session(owner_id,fingerprint,version_id,expires_ms) VALUES(?,?,?,?) "
        "ON DUPLICATE KEY UPDATE fingerprint=VALUES(fingerprint),version_id=VALUES(version_id),expires_ms=VALUES(expires_ms)",
        {s.owner,s.fingerprint,to_string(s.version),to_string(s.expires)});
}
string actor(Db& db,const string& token){
    return one(db,"SELECT l.userAccount FROM bh_session b JOIN login l ON b.owner_id=l.id "
        "WHERE b.fingerprint=? AND l.isBan=0 AND b.version_id=l.sessionVersion AND b.expires_ms>?",
        {digest(token),to_string(clockMs(db))});
}
}
