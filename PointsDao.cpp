#include "PointsDao.h"
#include "SystemNoticeDao.h"
#include "DatabaseConnectionPool.h"
#include "AccessPolicy.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <algorithm>
#include <atomic>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <charconv>

namespace points {
namespace {
using Db = sql::Connection;
using Row = sql::ResultSet;
using Args = std::vector<string>;
using std::to_string;
auto prepare(Db& db, const string& query, const Args& args) {
    std::unique_ptr<sql::PreparedStatement> cmd(db.prepareStatement(query));
    unsigned i = 0;
    for (auto& a : args) cmd->setString(++i, a);
    return cmd;
}
template<class F> void read(Db& db, const string& query, const Args& args, F consume) {
    auto cmd = prepare(db,query,args);
    std::unique_ptr<Row> rows(cmd->executeQuery());
    while (rows->next()) consume(*rows);
}
string col(Row& r, int i) { return r.getString(i).asStdString(); }
string one(Db& db, const string& query, const Args& args = {}) {
    string value;
    read(db,query,args,[&](Row& r){ value=col(r,1); });
    return value;
}
int write(Db& db, const string& query, const Args& args) {
    return prepare(db,query,args)->executeUpdate();
}
Number clockMs(Db& db) {
    return std::stoll(one(db,"SELECT CAST(UNIX_TIMESTAMP(NOW(3))*1000 AS SIGNED)"));
}
void check(bool ok, int code=403) { if (!ok) throw code; }

// Every credit/debit uses the same locked wallet and immutable entry in one transaction.
void post(Db& db, const string& owner, const string& kind, int delta,
          const string& gift, const string& key, const string& note, Number now) {
    write(db,"INSERT INTO point_wallet(owner_id) VALUES(?) ON DUPLICATE KEY UPDATE balance=balance",{owner});
    check(write(db,"UPDATE point_wallet SET balance=balance+CAST(? AS SIGNED) "
                   "WHERE owner_id=? AND balance+CAST(? AS SIGNED)>=0",
                {to_string(delta),owner,to_string(delta)})==1,422);
    check(write(db,"INSERT INTO point_entry(owner_id,kind,delta,balance_after,gift_id,request_key,note,created_ms) "
                   "SELECT owner_id,?,?,balance,NULLIF(?,''),NULLIF(?,''),?,? FROM point_wallet WHERE owner_id=?",
                {kind,to_string(delta),gift,key,note,to_string(now),owner})==1,500);
}
PointGiftModel loadGift(Db& db, const string& id, bool lock) {
    PointGiftModel g;
    read(db,string("SELECT id,sender,recipient,group_id,mode,total,remaining,shares,available,state,note,"
                   "created_ms,expires_ms,message_id FROM point_gift WHERE id=?")+(lock?" FOR UPDATE":""),
         {id},[&](Row& r){
        g.id=col(r,1); g.sender=col(r,2); g.recipient=col(r,3); g.group=col(r,4);
        g.mode=col(r,5); g.total=r.getInt(6); g.remaining=r.getInt(7); g.shares=r.getInt(8);
        g.available=r.getInt(9); g.state=col(r,10); g.note=col(r,11);
        g.created=r.getInt64(12); g.expires=r.getInt64(13); g.messageId=r.getInt64(14);
    });
    check(g.id==id && !id.empty(),404);
    return g;
}
void refund(Db& db, PointGiftModel& g, Number now, const string& state, Args& recipients) {
    check(write(db,"UPDATE point_gift SET remaining=0,available=0,state=? WHERE id=? AND state='open'",
                {state,g.id})==1,409);
    post(db,g.sender,"refund",g.remaining,g.id,"",g.note,now);
    const bool direct = g.mode=="direct";
    const auto kind = state=="returned" ? "gift_returned" : direct ? "gift_expired" : "bag_expired";
    recipients.push_back(notices::SystemNoticeDao::append(db,
        {g.sender,0,kind,g.id,"",g.remaining,now}));
    if (direct && state=="expired") {
        const auto recipient = notices::SystemNoticeDao::append(db,
            {g.recipient,0,"gift_missed",g.id,"",g.remaining,now});
        if (!recipient.empty()) recipients.push_back(recipient);
    }
    g.state=state;
    g.remaining=g.available=0;
}
string sessionId(string a, string b) {
    auto numeric=[](const string& text, Number& value){
        const auto end=text.data()+text.size();
        const auto result=std::from_chars(text.data(),end,value);
        return result.ec==std::errc{} && result.ptr==end;
    };
    Number x=0,y=0;
    if ((numeric(a,x) && numeric(b,y)) ? x<=y : a<b) std::swap(a,b);
    return a+"_"+b;
}
string cardText(const PointGiftModel& g) {
    // Stable chat wire tags for previously released clients. Display labels are separate.
    if (g.mode=="direct") return u8"[积分赠礼] #"+g.id+" "+to_string(g.total);
    return u8"[积分福袋] #"+g.id+" "+to_string(g.shares)+(g.mode=="equal"?" equal":" random");
}
void storeMessage(Db& db, PointGiftModel& g) {
    g.content=cardText(g);
    const auto& a=g.senderName;
    const auto& b=g.targetName;
    const auto at=to_string(g.created);
    if (g.mode=="direct") {
        g.session=sessionId(a,b);
        g.audience={b};
        // Separate from millisecond client IDs. The record primary key stays auto-increment.
        g.messageId=4000000000000000LL+std::stoll(g.id);
        const auto mid=to_string(g.messageId);
        write(db,"INSERT INTO chatrecord(msgId,sendUserId,receiveType,receiveId,msgType,msgContent,"
                 "msgStatus,sendTime,readTime,extendInfo,sessionId) VALUES(?,?,1,?,1,?,1,?,0,'{}',?)",
              {mid,a,b,g.content,at,g.session});
        write(db,"INSERT INTO conversations(convId,convType,user1Id,user2Id,groupId,lastMsg,lastMsgId,"
                 "lastSenderId,user1UnreadCount,user2UnreadCount,updateTime,user2isValid,user1isVaild) "
                 "VALUES(?,1,?,?,'',?,?,?,0,1,?,1,1) ON DUPLICATE KEY UPDATE lastMsg=VALUES(lastMsg),"
                 "lastMsgId=VALUES(lastMsgId),lastSenderId=VALUES(lastSenderId),updateTime=VALUES(updateTime),"
                 "user1UnreadCount=user1UnreadCount+IF(user1Id=?,1,0),"
                 "user2UnreadCount=user2UnreadCount+IF(user2Id=?,1,0),user2isValid=1,user1isVaild=1",
              {g.session,a,b,u8"[星贝赠礼]",mid,a,at,b,b});
        bool matched=false;
        read(db,"SELECT user1Id,user2Id FROM conversations WHERE convId=? FOR UPDATE",{g.session},
             [&](Row& r){matched=access_policy::pairMatches(col(r,1),col(r,2),a,b);});
        check(matched);
    } else {
        g.session=g.group;
        write(db,"INSERT INTO groupMessage(groupId,senderId,msgType,msgContent,extendInfo,fileSize,sendTime,isDeleted,isRead)"
                 " VALUES(?,?,1,?,'{}',0,?,0,0)",{g.group,a,g.content,at});
        const auto mid=one(db,"SELECT LAST_INSERT_ID()");
        g.messageId=std::stoll(mid);
        string valid=a;
        for (const auto& user:g.audience) valid+="_"+user;
        write(db,"INSERT INTO groupMsgRead(msgId,userId,readTime) SELECT ?,userId,0 FROM groupMember "
                 "WHERE groupId=? AND isQuit=0 AND userId<>?",{mid,g.group,a});
        write(db,"INSERT INTO groupConversations(groupId,updateTime,lastSenderId,lastMsg,validList,msgType) "
                 "VALUES(?,?,?,?,?,0) ON DUPLICATE KEY UPDATE updateTime=VALUES(updateTime),"
                 "lastSenderId=VALUES(lastSenderId),lastMsg=VALUES(lastMsg),validList=VALUES(validList),msgType=0",
              {g.group,at,a,u8"[星贝福袋]",valid});
    }
    write(db,"UPDATE point_gift SET message_id=? WHERE id=?",{to_string(g.messageId),g.id});
}
void send(Db& db, const Command& c, Result& out, const string& targetId) {
    auto& g=out.gift;
    g.sender=out.wallet.owner; g.senderName=c.actor;
    g.mode=c.mode; g.targetName=c.target; g.note=c.note;
    g.group="0"; g.recipient="0";
    if (c.mode=="direct") {
        check(!targetId.empty() && g.sender!=targetId);
        g.recipient=targetId;
        const Args args{c.actor,c.target,c.target,c.actor};
        check(!one(db,"SELECT 1 FROM friendrelation WHERE status=1 AND ((fromUserId=? AND toUserId=?) "
                      "OR (fromUserId=? AND toUserId=?)) LIMIT 1 FOR SHARE",args).empty());
        check(one(db,"SELECT 1 FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) OR "
                     "(blockerUserName=? AND blockedUserName=?) LIMIT 1 FOR SHARE",args).empty());
    } else {
        g.group=c.target;
        bool active=false;
        read(db,"SELECT m.userId,m.isMuted FROM groupMember m JOIN groupChat g ON m.groupId=g.groupId "
                "WHERE m.groupId=? AND g.isActive=1 AND m.isQuit=0 FOR SHARE",{g.group},[&](Row& r){
            auto name=col(r,1);
            if (name==c.actor) active=r.getInt(2)==0;
            else g.audience.push_back(name);
        });
        check(active);
        check(g.audience.size()>=static_cast<size_t>(c.shares),412);
    }
    g.created=clockMs(db); g.expires=g.created+86400000;
    g.shares=g.available=c.shares; g.total=g.remaining=c.amount; g.state="open";
    write(db,"INSERT INTO point_gift(sender,recipient,group_id,mode,total,remaining,shares,available,state,note,"
             "created_ms,expires_ms) VALUES(?,?,?,?,?,?,?,?,'open',?,?,?)",
          {g.sender,g.recipient,g.group,g.mode,to_string(c.amount),to_string(c.amount),
           to_string(c.shares),to_string(c.shares),c.note,to_string(g.created),to_string(g.expires)});
    g.id=one(db,"SELECT LAST_INSERT_ID()");
    post(db,g.sender,"send",-c.amount,g.id,c.key,c.note,g.created);
    storeMessage(db,g);
    out.publish=true;
}

// Lock login rows in primary key order before any gift/wallet locks. This also
// serializes deletion, double taps and different operations on the same balance.
string resolve(Db& db, const Command& c, Result& out, string& account) {
    const bool admin=!c.admin.empty();
    const bool direct=c.op=="send" && c.mode=="direct";
    string targetId;
    string query="SELECT id,userAccount,isBan FROM login WHERE ";
    Args args;
    if (admin) { query+="id=CAST(? AS UNSIGNED)"; args={c.owner}; }
    else { query+="userAccount IN (?,?)"; args={c.actor,direct?c.target:c.actor}; }
    query+=" ORDER BY id";
    if (c.op!="list" && c.op!="balance" && c.op!="shop" && c.op!="peerStyles") query+=" FOR UPDATE";
    read(db,query,args,[&](Row& r){
        const auto name=col(r,2);
        check(admin ? (c.op=="list" || r.getInt(3)!=2) : r.getInt(3)==0);
        if (admin || name==c.actor) {
            account=name;
            out.wallet.owner=col(r,1);
        } else if (direct && name==c.target) targetId=col(r,1);
    });
    check(!out.wallet.owner.empty());
    return targetId;
}
void history(Db& db, const Command& c, Result& out) {
    auto owner=out.wallet.owner;
    auto balance=one(db,"SELECT balance FROM point_wallet WHERE owner_id=?",{owner});
    out.wallet.balance=balance.empty()?0:std::stoll(balance);
    if (c.op=="balance") return;
    out.pending=std::stoll(one(db,"SELECT COALESCE(SUM(remaining),0) FROM point_gift "
        "WHERE recipient=? AND state='open' AND expires_ms>?",{owner,to_string(clockMs(db))}));
    if (c.filter=="pending") {
        Args args{owner,to_string(clockMs(db))};
        if (!c.before.empty()) args.push_back(c.before);
        read(db,string("SELECT g.id,g.total,g.note,g.created_ms,COALESCE(NULLIF(u.nickName,''),l.userAccount)"
             " FROM point_gift g JOIN login l ON l.id=g.sender LEFT JOIN userinfo u ON u.userName=l.userAccount"
             " WHERE g.recipient=? AND g.state='open' AND g.expires_ms>?")+
             (c.before.empty()?"":" AND g.id<CAST(? AS UNSIGNED)")+" ORDER BY g.id DESC LIMIT 21",args,
             [&](Row& r){
                 PointEntryModel e;
                 e.owner=owner; e.id=e.gift=col(r,1); e.kind="pending"; e.delta=r.getInt(2);
                 e.note=col(r,3); e.created=r.getInt64(4); e.peer=col(r,5); e.state="open"; e.mode="direct";
                 out.entries.push_back(e);
             });
        return;
    }
    string where=" WHERE e.owner_id=?";
    Args args{owner};
    if (!c.before.empty()) { where+=" AND e.id<CAST(? AS UNSIGNED)"; args.push_back(c.before); }
    if (c.filter=="in") where+=" AND e.delta>0";
    if (c.filter=="out") where+=" AND e.delta<0";
    read(db,"SELECT e.id,IF(e.request_key LIKE 'shop:%' OR e.request_key LIKE 'bh:%','shop',e.kind),e.delta,e.balance_after,e.gift_id,e.note,e.created_ms,g.state,g.mode,"
            "COALESCE(NULLIF(u.nickName,''),l.userAccount,''),gc.groupName FROM point_entry e "
            "LEFT JOIN point_gift g ON g.id=e.gift_id "
            "LEFT JOIN groupChat gc ON gc.groupId=g.group_id "
            "LEFT JOIN login l ON l.id=IF(e.kind='claim',g.sender,g.recipient) "
            "LEFT JOIN userinfo u ON u.userName=l.userAccount"+where+" ORDER BY e.id DESC LIMIT 21",args,
         [&](Row& r){
        PointEntryModel e;
        e.owner=owner; e.id=col(r,1); e.kind=col(r,2); e.delta=r.getInt(3);
        e.after=r.getInt64(4); e.gift=col(r,5); e.note=col(r,6); e.created=r.getInt64(7);
        e.state=col(r,8); e.mode=col(r,9); e.peer=col(r,10); e.groupName=col(r,11);
        out.entries.push_back(e);
    });
}
// Built-in fallback catalog when star_suite_catalog has not yet been migrated.
std::vector<StarSuiteCatalogModel> builtinCatalog() {
    static const struct Seed {
        int id; const char* name; const char* tagline; const char* badge;
        int price; const char* pieces[5]; const char* wall; const char* theme;
    } seeds[defaultSuiteCount] = {
        {1, u8"浅海鲸歌", u8"潮汐青 · 珍珠气泡 · 浮光掠影", u8"人气首发", 588,
         {u8"潮汐青", u8"浅海鲸歌", u8"海盐珍珠", u8"贝壳花冠", u8"水珠飞溅"}, "asset:bg0",
         R"({"darkLocked":false,"accentLight":"#007B8A","accentDark":"#67EFE6","accentEndLight":"#0EA5B7","accentEndDark":"#22D3EE","highlight":"#79EEE6","lightBg":"#E4F8FA","darkBg":"#072128","deep":"#073F49","motif":"oceanBubbles","iconPack":1})"},
        {2, u8"星环漫游", u8"星夜紫 · 银河雪山 · 流星微光", u8"暗夜限定", 688,
         {u8"星夜紫", u8"星环漫游", u8"星河之约", u8"行星轨道", u8"星芒散落"}, "asset:bg1",
         R"({"darkLocked":true,"accentLight":"#6D3FD1","accentDark":"#CDB2FF","accentEndLight":"#9353F5","accentEndDark":"#9D73F9","highlight":"#D9C2FF","lightBg":"#EEE8FC","darkBg":"#0F122B","deep":"#332059","motif":"cosmicStars","iconPack":2})"},
        {3, u8"樱糖云梦", u8"蜜桃粉 · 樱花云堡 · 落樱丝带", u8"浪漫甜系", 628,
         {u8"蜜桃粉", u8"樱糖云梦", u8"丝带物语", u8"樱花蝴蝶结", u8"樱花飘落"}, "asset:bg2",
         R"({"darkLocked":false,"accentLight":"#C0386B","accentDark":"#FFB2CE","accentEndLight":"#EC5C8F","accentEndDark":"#F472B6","highlight":"#FFB6D1","lightBg":"#FFEEF6","darkBg":"#291321","deep":"#572239","motif":"sakuraPetals","iconPack":3})"},
        {4, u8"苍穹跃迁", u8"量子深空 · 轨道空间站 · 全息跃迁", u8"硬核科幻", 728,
         {u8"量子深空", u8"苍穹跃迁", u8"曲率脉冲", u8"轨道雷达环", u8"全息雷达"}, "asset:bg3",
         R"({"darkLocked":true,"accentLight":"#0284C7","accentDark":"#38E8FF","accentEndLight":"#06B6D4","accentEndDark":"#3B82F6","highlight":"#A5F3FC","lightBg":"#E6F4FA","darkBg":"#060D1A","deep":"#052138","motif":"quantumOrbit","iconPack":4})"},
        {5, u8"星海晨曦", u8"白银星舰 · 太阳帆晨曦 · 明快未来", u8"白银未来", 698,
         {u8"银翼太空", u8"星海晨曦", u8"银翼光匣", u8"太阳帆金环", u8"星尘推进"}, "asset:bg4",
         R"({"darkLocked":false,"accentLight":"#1D63DC","accentDark":"#7DD3FC","accentEndLight":"#0EA5E9","accentEndDark":"#38BDF8","highlight":"#F59E0B","lightBg":"#EDF4FA","darkBg":"#0D1B2E","deep":"#0F2544","motif":"silverAurora","iconPack":5})"},
        {6, u8"夏森幽语", u8"盛夏绿林 · 丁达尔光束 · 萤火清溪", u8"森系治愈", 658,
         {u8"夏木青", u8"夏森幽语", u8"露叶青瓷", u8"绿叶萤环", u8"林叶萤火"}, "asset:bg5",
         R"({"darkLocked":false,"accentLight":"#15803D","accentDark":"#6EE7B7","accentEndLight":"#10B981","accentEndDark":"#34D399","highlight":"#BEF264","lightBg":"#ECFDF3","darkBg":"#081C12","deep":"#0E3522","motif":"summerForest","iconPack":6})"},
        {7, u8"初夏绮梦", u8"朝露蔷薇 · 丁香彩霞 · 蝶舞星纱", u8"青春少女", 688,
         {u8"绮梦霞", u8"初夏绮梦", u8"幻彩蝶语", u8"星纱花冠", u8"蝶舞星芒"}, "asset:bg6",
         R"({"darkLocked":false,"accentLight":"#D9468F","accentDark":"#F9A8D4","accentEndLight":"#9333EA","accentEndDark":"#D8B4FE","highlight":"#FDE68A","lightBg":"#FDF2F8","darkBg":"#1E1024","deep":"#4A1942","motif":"youthfulPrism","iconPack":7})"},
    };
    std::vector<StarSuiteCatalogModel> rows;
    for (int i = 0; i < defaultSuiteCount; ++i) {
        StarSuiteCatalogModel m;
        m.suiteId = seeds[i].id;
        m.name = seeds[i].name;
        m.tagline = seeds[i].tagline;
        m.badgeLabel = seeds[i].badge;
        m.bundlePrice = seeds[i].price;
        for (int k = 0; k < 5; ++k) {
            m.piecePrices[k] = piecePrices[k];
            m.pieceNames[k] = seeds[i].pieces[k];
        }
        m.wallpaperUrl = seeds[i].wall;
        m.themeJson = seeds[i].theme;
        m.status = 1;
        m.sortOrder = (i + 1) * 10;
        rows.push_back(std::move(m));
    }
    return rows;
}

std::array<int,5> parsePiecePrices(const string& csv) {
    std::array<int,5> out{218,168,128,138,108};
    std::stringstream ss(csv);
    string tok;
    int idx = 0;
    while (idx < 5 && std::getline(ss, tok, ',')) {
        try {
            const int v = std::stoi(tok);
            if (v > 0 && v <= 1000000) out[idx] = v;
        } catch (...) {}
        ++idx;
    }
    return out;
}

std::array<string,5> parsePieceNames(const string& joined, const string& fallbackName) {
    static const char* suffixes[5] = {u8"配色", u8"壁纸", u8"气泡", u8"头像框", u8"特效"};
    std::array<string,5> out;
    std::stringstream ss(joined);
    string tok;
    int idx = 0;
    while (idx < 5 && std::getline(ss, tok, '|')) {
        out[idx] = tok;
        ++idx;
    }
    for (int k = 0; k < 5; ++k) {
        if (out[k].empty()) out[k] = fallbackName + suffixes[k];
    }
    return out;
}

std::vector<StarSuiteCatalogModel> loadCatalog(Db& db) {
    std::vector<StarSuiteCatalogModel> rows;
    try {
        read(db,
             "SELECT suite_id,name,tagline,badge_label,bundle_price,piece_prices,piece_names,"
             "wallpaper_url,theme_json,status,sort_order,updated_ms "
             "FROM star_suite_catalog ORDER BY sort_order ASC, suite_id ASC",
             {}, [&](Row& r) {
            StarSuiteCatalogModel m;
            m.suiteId = r.getInt(1);
            m.name = col(r,2);
            m.tagline = col(r,3);
            m.badgeLabel = col(r,4);
            m.bundlePrice = r.getInt(5);
            m.piecePrices = parsePiecePrices(col(r,6));
            m.pieceNames = parsePieceNames(col(r,7), m.name);
            m.wallpaperUrl = col(r,8);
            m.themeJson = col(r,9);
            m.status = r.getInt(10);
            m.sortOrder = r.getInt(11);
            m.updatedMs = r.getInt64(12);
            if (m.suiteId >= 1 && m.suiteId <= maxSuiteId && m.bundlePrice > 0) {
                rows.push_back(std::move(m));
            }
        });
    } catch (...) {
        return builtinCatalog();
    }
    return rows.empty() ? builtinCatalog() : rows;
}

const StarSuiteCatalogModel* findSuite(const std::vector<StarSuiteCatalogModel>& rows, int id) {
    for (const auto& s : rows) if (s.suiteId == id) return &s;
    return nullptr;
}

void saveCatalogSuite(Db& db, const Command& c, Result& out) {
    check(!c.admin.empty(), 403);
    const auto now = clockMs(db);
    auto m = c.catalogEdit;
    if (c.op == "catalogToggle") {
        check(m.suiteId >= 1 && m.suiteId <= maxSuiteId, 400);
        check(m.status == 0 || m.status == 1, 400);
        const int updated = write(db,
            "UPDATE star_suite_catalog SET status=?, updated_ms=? WHERE suite_id=?",
            {to_string(m.status), to_string(now), to_string(m.suiteId)});
        check(updated == 1, 404);
        write(db, "INSERT INTO admin_event(at_ms,kind,actor,account,reason) VALUES(?,?,?,?,?)",
            {to_string(now), "shopToggle", c.admin, "",
             string("suite#") + to_string(m.suiteId) + (m.status == 1 ? u8" 上架" : u8" 下架")});
        out.catalogSuites = loadCatalog(db);
        return;
    }
    if (m.suiteId == 0) {
        const auto maxStr = one(db, "SELECT COALESCE(MAX(suite_id), 0) FROM star_suite_catalog");
        m.suiteId = (maxStr.empty() ? 0 : std::stoi(maxStr)) + 1;
    }
    check(m.suiteId >= 1 && m.suiteId <= maxSuiteId, 400);
    string priceCsv;
    string namesJoined;
    for (int k = 0; k < 5; ++k) {
        if (k > 0) { priceCsv += ","; namesJoined += "|"; }
        priceCsv += to_string(m.piecePrices[k]);
        namesJoined += m.pieceNames[k];
    }
    write(db,
          "INSERT INTO star_suite_catalog "
          "(suite_id,name,tagline,badge_label,bundle_price,piece_prices,piece_names,"
          "wallpaper_url,theme_json,status,sort_order,updated_ms) "
          "VALUES(?,?,?,?,?,?,?,?,?,?,?,?) "
          "ON DUPLICATE KEY UPDATE "
          "name=VALUES(name),tagline=VALUES(tagline),badge_label=VALUES(badge_label),"
          "bundle_price=VALUES(bundle_price),piece_prices=VALUES(piece_prices),"
          "piece_names=VALUES(piece_names),wallpaper_url=VALUES(wallpaper_url),"
          "theme_json=VALUES(theme_json),status=VALUES(status),"
          "sort_order=VALUES(sort_order),updated_ms=VALUES(updated_ms)",
          {to_string(m.suiteId), m.name, m.tagline, m.badgeLabel,
           to_string(m.bundlePrice), priceCsv, namesJoined,
           m.wallpaperUrl, m.themeJson, to_string(m.status),
           to_string(m.sortOrder), to_string(now)});
    write(db, "INSERT INTO admin_event(at_ms,kind,actor,account,reason) VALUES(?,?,?,?,?)",
        {to_string(now), "shopSave", c.admin, "",
         string("suite#") + to_string(m.suiteId) + " " + m.name + " " + to_string(m.bundlePrice)});
    out.catalogSuites = loadCatalog(db);
}

std::vector<StarEffectCatalogModel> builtinEffects() {
    static const struct Seed {
        const char* id; const char* title; const char* subtitle;
        const char* badge; const char* cat; int price; int sort;
    } seeds[] = {
        {"dragon",    u8"金龙腾云",     u8"鎏金神龙 · 盘空贺喜",     u8"传说限定", "epic",  168, 10},
        {"coins",     u8"暴富金币雨",   u8"星贝满仓 · 财源滚滚",     u8"人气爆款", "epic",  128, 20},
        {"butterfly", u8"蝶梦花舞",     u8"琉璃彩蝶 · 星纱翩跹",     u8"浪漫唯美", "epic",  128, 30},
        {"thunder",   u8"雷霆一击",     u8"量子惊雷 · 碎屏炸场",     u8"科幻高能", "epic",  118, 40},
        {"aurora",    u8"极光初雪",     u8"极夜流光 · 漫雪温柔",     u8"治愈清冷", "epic",   98, 50},
        {"tomato",    u8"满屏烂番茄",   u8"吐槽必杀 · 糊你一脸",     u8"恶搞整蛊", "funny",  88, 60},
        {"poop",      u8"黄金便便雨",   u8"尊贵空投 · 友谊考验",     u8"沙雕整蛊", "funny",  88, 70},
        {"hammer",    u8"千吨大锤暴击", u8"已读不回 · 物理唤醒",     u8"催命神器", "funny",  98, 80},
        {"kiss",      u8"狂风大红唇",   u8"MUA爆全屏 · 强制贴贴",    u8"社死恶搞", "funny",  98, 90},
    };
    std::vector<StarEffectCatalogModel> rows;
    for (const auto& s : seeds) {
        StarEffectCatalogModel m;
        m.effectId = s.id;
        m.title = s.title;
        m.subtitle = s.subtitle;
        m.badgeLabel = s.badge;
        m.category = s.cat;
        m.price = s.price;
        m.status = 1;
        m.sortOrder = s.sort;
        rows.push_back(std::move(m));
    }
    return rows;
}

void ensureEffectTables(Db& db) {
    static std::atomic<bool> initialized{false};
    if (initialized.load(std::memory_order_acquire)) return;
    try {
        write(db,
            "CREATE TABLE IF NOT EXISTS star_effect_catalog ("
            "effect_id VARCHAR(32) PRIMARY KEY,"
            "title VARCHAR(64) NOT NULL,"
            "subtitle VARCHAR(128) NOT NULL DEFAULT '',"
            "badge_label VARCHAR(32) NOT NULL DEFAULT '',"
            "category VARCHAR(16) NOT NULL DEFAULT 'epic',"
            "price INT UNSIGNED NOT NULL,"
            "status TINYINT UNSIGNED NOT NULL DEFAULT 1,"
            "sort_order INT NOT NULL DEFAULT 100,"
            "updated_ms BIGINT NOT NULL DEFAULT 0,"
            "config_json MEDIUMTEXT NULL,"
            "CONSTRAINT chk_star_effect_price CHECK (price BETWEEN 1 AND 1000000),"
            "CONSTRAINT chk_star_effect_status CHECK (status IN (0, 1))"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4", {});
        const auto hasCfgCol = one(db,
            "SELECT COUNT(*) FROM information_schema.COLUMNS "
            "WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME='star_effect_catalog' "
            "AND COLUMN_NAME='config_json'", {});
        if (hasCfgCol == "0") {
            write(db, "ALTER TABLE star_effect_catalog ADD COLUMN config_json MEDIUMTEXT NULL", {});
        }
        write(db,
            "CREATE TABLE IF NOT EXISTS star_effect_order ("
            "entry_id BIGINT UNSIGNED PRIMARY KEY,"
            "owner_id INT NOT NULL,"
            "effect_id VARCHAR(32) NOT NULL,"
            "bundle_group VARCHAR(16) NOT NULL DEFAULT '',"
            "granted_ids VARCHAR(255) NOT NULL,"
            "KEY idx_star_effect_order_owner (owner_id, entry_id)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4", {});
        for (const auto& m : builtinEffects()) {
            write(db,
                "INSERT IGNORE INTO star_effect_catalog "
                "(effect_id,title,subtitle,badge_label,category,price,status,sort_order,updated_ms) "
                "VALUES(?,?,?,?,?,?,?,?,0)",
                {m.effectId, m.title, m.subtitle, m.badgeLabel, m.category,
                 to_string(m.price), to_string(m.status), to_string(m.sortOrder)});
        }
        initialized.store(true, std::memory_order_release);
    } catch (...) {
        // Fallback silently if DB account lacks DDL privilege; tables may already be migrated via SQL.
    }
}

std::vector<StarEffectCatalogModel> loadEffectCatalog(Db& db) {
    std::vector<StarEffectCatalogModel> rows;
    try {
        read(db,
            "SELECT effect_id,title,subtitle,badge_label,category,price,status,sort_order,updated_ms,"
            "COALESCE(config_json,'') "
            "FROM star_effect_catalog ORDER BY sort_order ASC, effect_id ASC",
            {}, [&](Row& r) {
            StarEffectCatalogModel m;
            m.effectId = col(r, 1);
            m.title = col(r, 2);
            m.subtitle = col(r, 3);
            m.badgeLabel = col(r, 4);
            m.category = col(r, 5);
            m.price = r.getInt(6);
            m.status = r.getInt(7);
            m.sortOrder = r.getInt(8);
            m.updatedMs = r.getInt64(9);
            m.configJson = col(r, 10);
            if (!m.effectId.empty() && m.price > 0) rows.push_back(std::move(m));
        });
    } catch (...) {
        return builtinEffects();
    }
    return rows.empty() ? builtinEffects() : rows;
}

const StarEffectCatalogModel* findEffect(const std::vector<StarEffectCatalogModel>& rows, const string& id) {
    for (const auto& e : rows) if (e.effectId == id) return &e;
    return nullptr;
}

void saveEffectCatalog(Db& db, const Command& c, Result& out) {
    check(!c.admin.empty(), 403);
    const auto now = clockMs(db);
    const auto& m = c.effectEdit;
    check(!m.effectId.empty(), 400);
    if (c.op == "effectCatalogToggle") {
        check(m.status == 0 || m.status == 1, 400);
        const int updated = write(db,
            "UPDATE star_effect_catalog SET status=?, updated_ms=? WHERE effect_id=?",
            {to_string(m.status), to_string(now), m.effectId});
        check(updated == 1, 404);
        write(db, "INSERT INTO admin_event(at_ms,kind,actor,account,reason) VALUES(?,?,?,?,?)",
            {to_string(now), "effectToggle", c.admin, "",
             string("effect:") + m.effectId + (m.status == 1 ? u8" 上架" : u8" 下架")});
        out.catalogEffects = loadEffectCatalog(db);
        return;
    }
    if (!m.configJson.empty()) {
        write(db,
            "INSERT INTO star_effect_catalog "
            "(effect_id,title,subtitle,badge_label,category,price,status,sort_order,updated_ms,config_json) "
            "VALUES(?,?,?,?,?,?,?,?,?,?) "
            "ON DUPLICATE KEY UPDATE "
            "title=VALUES(title),subtitle=VALUES(subtitle),badge_label=VALUES(badge_label),"
            "category=VALUES(category),price=VALUES(price),status=VALUES(status),"
            "sort_order=VALUES(sort_order),updated_ms=VALUES(updated_ms),config_json=VALUES(config_json)",
            {m.effectId, m.title, m.subtitle, m.badgeLabel, m.category,
             to_string(m.price), to_string(m.status), to_string(m.sortOrder), to_string(now), m.configJson});
    } else {
        write(db,
            "INSERT INTO star_effect_catalog "
            "(effect_id,title,subtitle,badge_label,category,price,status,sort_order,updated_ms) "
            "VALUES(?,?,?,?,?,?,?,?,?) "
            "ON DUPLICATE KEY UPDATE "
            "title=VALUES(title),subtitle=VALUES(subtitle),badge_label=VALUES(badge_label),"
            "category=VALUES(category),price=VALUES(price),status=VALUES(status),"
            "sort_order=VALUES(sort_order),updated_ms=VALUES(updated_ms)",
            {m.effectId, m.title, m.subtitle, m.badgeLabel, m.category,
             to_string(m.price), to_string(m.status), to_string(m.sortOrder), to_string(now)});
    }
    write(db, "INSERT INTO admin_event(at_ms,kind,actor,account,reason) VALUES(?,?,?,?,?)",
        {to_string(now), "effectSave", c.admin, "",
         string("effect:") + m.effectId + " " + m.title + " " + to_string(m.price)});
    out.catalogEffects = loadEffectCatalog(db);
}

void loadEffectInventory(Db& db, Result& out) {
    out.catalogEffects = loadEffectCatalog(db);
    out.effectOrders.clear();
    out.ownedEffects.clear();
    out.effectSpentByCategory.clear();
    const auto& owner = out.wallet.owner;
    std::set<string> ownedSet;
    try {
        read(db,
            "SELECT o.entry_id,o.effect_id,o.bundle_group,o.granted_ids,"
            "e.delta,e.balance_after,e.request_key,e.note,e.created_ms,e.owner_id,e.kind "
            "FROM star_effect_order o JOIN point_entry e ON e.id=o.entry_id "
            "WHERE o.owner_id=? ORDER BY o.entry_id DESC",
            {owner}, [&](Row& r) {
            StarEffectOrderModel o;
            o.owner = owner;
            o.entryId = col(r, 1);
            o.effectId = col(r, 2);
            o.bundleGroup = col(r, 3);
            o.grantedIds = col(r, 4);
            auto& e = o.entry;
            e.id = o.entryId;
            e.delta = r.getInt(5);
            e.after = r.getInt64(6);
            e.key = col(r, 7);
            e.note = col(r, 8);
            e.created = r.getInt64(9);
            e.owner = col(r, 10);
            e.kind = col(r, 11);
            check(e.owner == owner && e.kind == "deduct" && e.key.rfind("fx:", 0) == 0 &&
                  e.delta < 0 && e.delta >= -1000000, 500);
            string cat = o.bundleGroup;
            std::stringstream ss(o.grantedIds);
            string tok;
            while (std::getline(ss, tok, ',')) {
                if (tok.empty()) continue;
                ownedSet.insert(tok);
                if (cat.empty()) {
                    if (const auto* item = findEffect(out.catalogEffects, tok)) cat = item->category;
                }
            }
            if (!cat.empty()) out.effectSpentByCategory[cat] += (-e.delta);
            out.effectOrders.push_back(std::move(o));
        });
    } catch (...) {
        // Older DB without star_effect_order yet.
    }
    out.ownedEffects.assign(ownedSet.begin(), ownedSet.end());
}

void loadShop(Db& db, Result& out);
void buyEffect(Db& db, const Command& c, Result& out) {
    // Idempotent replay check
    for (const auto& o : out.effectOrders) {
        if (o.entry.key != c.key) continue;
        check(o.effectId == c.effectId && -o.entry.delta == c.amount, 409);
        out.receipt = o.entryId;
        return;
    }
    std::set<string> ownedSet(out.ownedEffects.begin(), out.ownedEffects.end());
    int cost = 0;
    string bundleGroup;
    string grantedCsv;
    string note;

    if (c.effectId == "bundle:epic" || c.effectId == "bundle:funny") {
        bundleGroup = (c.effectId == "bundle:epic") ? "epic" : "funny";
        const int bundlePrice = (bundleGroup == "epic") ? effectEpicBundlePrice : effectFunnyBundlePrice;
        int missingSum = 0;
        std::vector<string> toGrant;
        for (const auto& item : out.catalogEffects) {
            if (item.category != bundleGroup || item.status != 1) continue;
            if (ownedSet.count(item.effectId)) continue;
            toGrant.push_back(item.effectId);
            missingSum += item.price;
        }
        check(!toGrant.empty() && missingSum > 0, 409);
        const int spent = out.effectSpentByCategory[bundleGroup];
        const int remainingBundle = (std::max)(1, bundlePrice - spent);
        cost = (std::min)(missingSum, remainingBundle);
        check(cost > 0 && cost == c.amount, 409);
        for (size_t i = 0; i < toGrant.size(); ++i) {
            if (i > 0) grantedCsv += ",";
            grantedCsv += toGrant[i];
        }
        note = (bundleGroup == "epic")
            ? u8"特效表情 · 史诗浪漫礼盒"
            : u8"特效表情 · 恶搞整蛊礼盒";
    } else {
        const auto* item = findEffect(out.catalogEffects, c.effectId);
        check(item != nullptr && item->status == 1, 409);
        check(!ownedSet.count(item->effectId), 409);
        cost = item->price;
        check(cost > 0 && cost == c.amount, 409);
        grantedCsv = item->effectId;
        note = string(u8"特效表情 · ") + item->title;
    }

    post(db, out.wallet.owner, "deduct", -cost, "", c.key, note, clockMs(db));
    auto id = one(db, "SELECT LAST_INSERT_ID()");
    check(write(db,
        "INSERT INTO star_effect_order(entry_id,owner_id,effect_id,bundle_group,granted_ids) "
        "VALUES(?,?,?,?,?)",
        {id, out.wallet.owner, c.effectId, bundleGroup, grantedCsv}) == 1, 500);
    out.receipt = id;
    out.orders.clear();
    out.unlocked.clear();
    out.spent.clear();
    loadShop(db, out);
    loadEffectInventory(db, out);
    check(!out.effectOrders.empty() && out.effectOrders.front().entryId == id, 500);
}

// Same lock order as gifts and admin adjustments: account, then wallet.
// A purchase row and its ledger entry together represent a permanent grant.
void loadShop(Db& db, Result& out) {
    out.catalogSuites = loadCatalog(db);
    const auto& owner=out.wallet.owner;
    auto& w=out.outfit;
    w.owner=owner;
    read(db,"SELECT palette,wallpaper,bubble,frame,tap,revision FROM star_outfit WHERE owner_id=?",
         {owner},[&](Row& r){
        for(int k=0;k<5;++k) w.styles[k]=r.getInt(k+1);
        w.revision=r.getInt64(6);
    });
    read(db,"SELECT o.entry_id,o.suite,o.part,o.catalog,o.granted,e.delta,e.balance_after,"
            "e.request_key,e.note,e.created_ms,e.owner_id,e.kind "
            "FROM star_order o JOIN point_entry e ON e.id=o.entry_id "
            "WHERE o.owner_id=? ORDER BY o.entry_id DESC",{owner},[&](Row& r){
        StarOrderModel o;
        o.owner=owner; o.entryId=col(r,1); o.suite=r.getInt(2); o.part=r.getInt(3);
        o.catalog=r.getInt(4); o.granted=r.getInt(5);
        auto& e=o.entry;
        e.id=o.entryId; e.delta=r.getInt(6); e.after=r.getInt64(7); e.key=col(r,8);
        e.note=col(r,9); e.created=r.getInt64(10); e.owner=col(r,11); e.kind=col(r,12);
        check(e.owner==owner && e.kind=="deduct" && e.key.rfind("shop:",0)==0 &&
              e.delta<0 && e.delta>=-1000000 && o.suite>=1 && o.suite<=maxSuiteId &&
              o.part>=0 && o.part<=5 && o.granted>=1 && o.granted<=31,500);
        check(!(out.unlocked[o.suite]&o.granted),500);
        out.unlocked[o.suite]|=o.granted;
        out.spent[o.suite]-=e.delta;
        out.orders.push_back(o);
    });
    const auto balance=one(db,"SELECT balance FROM point_wallet WHERE owner_id=?",{owner});
    out.wallet.balance=balance.empty()?0:std::stoll(balance);
}
void buy(Db& db,const Command& c,Result& out) {
    for(const auto& o:out.orders) {
        if(o.entry.key!=c.key) continue;
        check(o.suite==c.suite && o.part==c.part && o.catalog==c.catalog &&
              -o.entry.delta==c.amount,409);
        out.receipt=o.entryId;
        return;
    }
    const auto* item = findSuite(out.catalogSuites, c.suite);
    check(item != nullptr && item->status == 1, 409);
    const int wanted=c.part==0?31:1<<(c.part-1);
    const int mask=out.unlocked[c.suite];
    const int due=item->bundlePrice-out.spent[c.suite];
    check(c.catalog==catalogVersion && due>0 && (mask&wanted)!=wanted,409);
    const int cost=c.part==0?due:(std::min)(due,item->piecePrices[c.part-1]);
    check(cost==c.amount,409); // never charge against a stale confirmation
    const int granted=(cost==due?31:wanted)&~mask;
    check(granted!=0 && cost>0,409);
    static const string parts[]={u8"完整套装",u8"应用配色",u8"聊天背景",u8"聊天气泡",u8"头像框",u8"按键特效"};
    const string note = item->name + " · " + parts[c.part];
    post(db,out.wallet.owner,"deduct",-cost,"",c.key,note,clockMs(db));
    auto id=one(db,"SELECT LAST_INSERT_ID()");
    check(write(db,"INSERT INTO star_order(entry_id,owner_id,suite,part,catalog,granted) "
                   "VALUES(?,?,?,?,?,?)",{id,out.wallet.owner,to_string(c.suite),to_string(c.part),
                   to_string(c.catalog),to_string(granted)})==1,500);
    out.receipt=id;
    out.orders.clear();
    out.unlocked.clear(); out.spent.clear();
    loadShop(db,out);
    check(!out.orders.empty() && out.orders.front().entryId==id,500);
}
void wear(Db& db,const Command& c,Result& out) {
    const auto& styles=c.outfit.styles;
    auto& w=out.outfit;
    if(styles==w.styles) return;
    check(c.outfit.revision==w.revision,409);
    Args args{w.owner};
    for(int k=0;k<5;++k) {
        const int s=styles[k];
        check(s==0 || (out.unlocked[s]&(1<<k)));
        args.push_back(to_string(s));
    }
    check(write(db,"INSERT INTO star_outfit(owner_id,palette,wallpaper,bubble,frame,tap,revision) "
                   "VALUES(?,?,?,?,?,?,1) ON DUPLICATE KEY UPDATE palette=VALUES(palette),"
                   "wallpaper=VALUES(wallpaper),bubble=VALUES(bubble),frame=VALUES(frame),"
                   "tap=VALUES(tap),revision=revision+1",args)>0,500);
    w.styles=styles;
    ++w.revision;
}
void peerStyles(Db& db,const Command& c,Result& out) {
    // Return only publicly worn outfit slots for chats and Space visits, never inventory.
    string query="SELECT DISTINCT l.userAccount,w.palette,w.wallpaper,w.bubble,w.frame,w.tap "
                 "FROM star_outfit w JOIN login l ON l.id=w.owner_id AND l.isBan=0 ";
    Args args;
    if(!c.target.empty()) {
        query+="WHERE l.userAccount=? AND (l.userAccount=? "
               "OR EXISTS (SELECT 1 FROM friendrelation WHERE status=1 "
               "AND ((fromUserId=? AND toUserId=?) OR (fromUserId=? AND toUserId=?))) "
               "OR EXISTS (SELECT 1 FROM groupMember m1 "
               "JOIN groupMember m2 ON m2.groupId=m1.groupId AND m2.isQuit=0 "
               "JOIN groupChat gc ON gc.groupId=m1.groupId AND gc.isActive=1 "
               "WHERE m1.isQuit=0 AND m1.userId=? AND m2.userId=?))";
        args={c.target,c.actor,c.actor,c.target,c.target,c.actor,c.actor,c.target};
    } else {
        query+="JOIN groupMember m ON m.userId=l.userAccount AND m.isQuit=0 "
               "JOIN groupChat g ON g.groupId=m.groupId AND g.isActive=1 "
               "JOIN groupMember me ON me.groupId=m.groupId AND me.isQuit=0 "
               "WHERE m.groupId=? AND me.userId=?";
        args={c.targetGroup,c.actor};
    }
    read(db,query,args,[&](Row& r){
        out.peers.push_back({col(r,1),r.getInt(2),r.getInt(3),r.getInt(4),r.getInt(5),r.getInt(6)});
    });
}
void act(Db& db, const Command& c, Result& out) {
    auto& g=out.gift;
    const auto& owner=out.wallet.owner;
    g=loadGift(db,c.gift,true);
    bool direct=g.mode=="direct";
    bool sender=owner==g.sender;
    const auto previous=one(db,"SELECT delta FROM point_entry WHERE gift_id=? AND owner_id=? AND kind='claim' FOR UPDATE",
                            {g.id,owner});
    out.mine=previous.empty()?0:std::stoi(previous);
    if (!sender && !out.mine) {
        if (direct) check(owner==g.recipient);
        else check(!one(db,"SELECT 1 FROM groupMember m JOIN groupChat g ON g.groupId=m.groupId "
                     "WHERE m.groupId=? AND m.userId=? AND m.isQuit=0 AND g.isActive=1 AND m.joinTime<=? FOR SHARE",
                     {g.group,c.actor,to_string(g.created)}).empty());
    }
    g.senderName=one(db,"SELECT userAccount FROM login WHERE id=?",{g.sender});
    // Only the sender receives the receipt list. Do not return other
    // members' balances, account identifiers or comments with these rows.
    if (sender && c.op=="detail") {
        read(db,"SELECT e.kind,e.delta,e.created_ms,COALESCE(NULLIF(u.nickName,''),'') "
                "FROM point_entry e LEFT JOIN login l ON l.id=e.owner_id "
                "LEFT JOIN userinfo u ON u.userName=l.userAccount WHERE e.gift_id=? "
                "AND e.kind IN ('claim','refund') ORDER BY e.id DESC LIMIT 201",{g.id},[&](Row& r){
            PointEntryModel receipt;
            receipt.kind=col(r,1); receipt.delta=r.getInt(2); receipt.created=r.getInt64(3);
            receipt.peer=col(r,4);
            out.entries.push_back(receipt);
        });
    }
    if (c.op=="return") check(direct && !sender);
    if (c.op=="claim") check(!sender);
    if (g.state!="open") return;
    const auto now=clockMs(db);
    if (now>=g.expires || c.op=="return") {
        refund(db,g,now,now>=g.expires?"expired":"returned",out.noticeAccounts);
        return;
    }
    if (sender || out.mine) return;
    if (c.op=="detail") { out.canClaim=true; return; }
    check(c.op=="claim");
    int delta=g.remaining/g.available;
    if (g.mode=="random" && g.available>1) {
        const int ceiling=(std::min)(g.remaining-g.available+1,2*g.remaining/g.available);
        std::random_device entropy;
        delta=std::uniform_int_distribution<int>(1,ceiling)(entropy);
    }
    g.remaining-=delta;
    if (--g.available==0) g.state="done";
    check(write(db,"UPDATE point_gift SET remaining=?,available=?,state=? WHERE id=? AND state='open'",
        {to_string(g.remaining),to_string(g.available),g.state,g.id})==1,409);
    post(db,owner,"claim",delta,g.id,"",g.note,now);
    if (g.state=="done") {
        out.noticeAccounts.push_back(notices::SystemNoticeDao::append(db,
            {g.sender,0,direct?"gift_claimed":"bag_completed",g.id,"",g.total,now}));
    }
    out.mine=delta;
}
#include "HunterDao.inl"
} // namespace

Result PointsDao::execute(const Command& c) {
    auto conn=DatabaseConnectionPool::instance().acquire();
    auto& db=*conn;
    const bool touchesEffects =
        (c.op=="shop" || c.op=="buyStyle" || c.op=="wearStyle" || c.op=="buyEffect" ||
         c.op=="effectLookup" ||
         c.op=="catalogList" || c.op=="effectCatalogList" ||
         c.op=="effectCatalogSave" || c.op=="effectCatalogToggle");
    if (touchesEffects) ensureEffectTables(db);
    db.setAutoCommit(false);
    Result out;
    if (c.op=="effectLookup") {
        out.catalogEffects = loadEffectCatalog(db);
        db.commit();
        return out;
    }
    if (c.op=="catalogList" || c.op=="catalogSave" || c.op=="catalogToggle") {
        if (c.op=="catalogList") {
            out.catalogSuites = loadCatalog(db);
            out.catalogEffects = loadEffectCatalog(db);
        } else {
            saveCatalogSuite(db, c, out);
        }
        db.commit();
        return out;
    }
    if (c.op=="effectCatalogList" || c.op=="effectCatalogSave" || c.op=="effectCatalogToggle") {
        if (c.op=="effectCatalogList") out.catalogEffects = loadEffectCatalog(db);
        else saveEffectCatalog(db, c, out);
        db.commit();
        return out;
    }
    string account;
    const auto targetId=resolve(db,c,out,account);
    const auto& owner=out.wallet.owner;
    if(c.op=="hunter") hunter(db,c,out);
    else if (c.op=="list" || c.op=="balance") history(db,c,out);
    else if (c.op=="peerStyles") peerStyles(db,c,out);
    else if (c.op=="shop" || c.op=="buyStyle" || c.op=="wearStyle" || c.op=="buyEffect") {
        loadShop(db,out);
        loadEffectInventory(db,out);
        if(c.op=="buyStyle") buy(db,c,out);
        if(c.op=="wearStyle") wear(db,c,out);
        if(c.op=="buyEffect") buyEffect(db,c,out);
    }
    else if (c.op=="send" || c.op=="grant" || c.op=="deduct") {
        const int delta=c.op=="grant"?c.amount:-c.amount;
        bool replay=false;
        string prior;
        read(db,"SELECT kind,delta,note,gift_id FROM point_entry WHERE owner_id=? AND request_key=? FOR UPDATE",
             {owner,c.key},[&](Row& r){
            replay=true;
            check(col(r,1)==c.op && r.getInt(2)==delta && col(r,3)==c.note,409);
            prior=col(r,4);
        });
        if (c.op=="send") {
            if (!replay) send(db,c,out,targetId);
            else {
                auto& g=out.gift;
                g=loadGift(db,prior,false);
                check(g.mode==c.mode && g.shares==c.shares &&
                      (c.mode=="direct"?g.recipient==targetId:g.group==c.target),409);
                g.senderName=c.actor;
                g.targetName=c.target;
                g.session=c.mode=="direct"?sessionId(c.actor,c.target):g.group;
                g.content=cardText(g);
            }
        } else if (!replay) {
            check(!c.admin.empty());
            const auto now=clockMs(db);
            post(db,owner,c.op,delta,"",c.key,c.note,now);
            const auto entry = one(db,"SELECT LAST_INSERT_ID()");
            out.noticeAccounts.push_back(notices::SystemNoticeDao::append(db,
                {owner,0,c.op=="grant"?"official_grant":"official_deduct",entry,c.note,c.amount,now}));
            write(db,"INSERT INTO admin_event(at_ms,kind,actor,account,reason) VALUES(?,?,?,?,?)",
                {to_string(now),c.op,c.admin,account,to_string(delta)+" "+c.note});
        }
    } else act(db,c,out);
    db.commit();
    return out;
}
std::vector<string> PointsDao::expire(bool* full) {
    if (full) *full = false;
    Args recipients;
    auto db=DatabaseConnectionPool::instance().acquire();
    db->setAutoCommit(false);
    // Bound each transaction and permit more than one server instance.
    constexpr int batchSize = 50;
    for (int i=0;i<batchSize;i++) {
        auto now=clockMs(*db);
        auto id=one(*db,"SELECT id FROM point_gift WHERE state='open' AND expires_ms<=? "
                        "ORDER BY expires_ms LIMIT 1 FOR UPDATE SKIP LOCKED",{to_string(now)});
        if (id.empty()) { db->commit(); break; }
        auto g=loadGift(*db,id,true);
        refund(*db,g,now,"expired",recipients);
        db->commit();
        if (full && i + 1 == batchSize) *full = true;
    }
    return recipients;
}
}
