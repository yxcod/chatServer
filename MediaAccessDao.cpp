#include "MediaAccessDao.h"
#include "AccessPolicy.h"
#include "Logger.h"
#include "UserBlockDao.h"
#include <initializer_list>

// All parameters are bound. Only fixed server-selected SQL fragments are joined.
bool MediaAccessDao::mayRead(const std::string& actor, const std::string& owner,
                             const std::string& name, int type) const {
    if (actor.empty() || !access_policy::safeSegment(owner) ||
        !access_policy::safeSegment(name) || type < 2 || type > 5) return false;
    if (actor == owner) return true;
    auto con = Logger::GetInstance().createConnection();
    if (!con) return false;
    auto exists = [&](const std::string& query, std::initializer_list<std::string> args) {
        std::unique_ptr<sql::PreparedStatement> stmt(con->prepareStatement(query + " LIMIT 1"));
        unsigned i = 0;
        for (const auto& arg : args) stmt->setString(++i, arg);
        std::unique_ptr<sql::ResultSet> rows(stmt->executeQuery());
        return rows && rows->next();
    };
    if (type == 2) {
        if (exists("SELECT 1 FROM userinfo WHERE userName=? AND BINARY avatar=?",
                   {owner,name})) return true;
        if (access_policy::groupNumber(owner) && name.rfind("head_",0)==0 &&
            exists("SELECT 1 FROM groupChat g JOIN groupMember gm ON gm.groupId=g.groupId "
                   "WHERE g.groupId=? AND BINARY g.groupAvatar=? AND gm.userId=? AND gm.isQuit=0",
                   {owner,name,actor})) return true;
    }

    // A file must be attached by its owner. Text messages containing a file
    // name are never grants. Old voice messages stored just the filename.
    std::string target = name;
    int kind = type;
    constexpr std::string_view suffix = ".cover.jpg";
    if (type == 2 && name.size()>suffix.size() &&
        name.compare(name.size()-suffix.size(),suffix.size(),suffix)==0) {
        target.resize(name.size()-suffix.size());
        kind = 4;
    }
    const std::string match = "msgType=" + std::to_string(kind) + " AND BINARY " +
        ((kind == 3 || kind == 5) ?
            std::string("IF(JSON_VALID(msgContent),JSON_UNQUOTE(JSON_EXTRACT(msgContent,'$.") +
            (kind == 3 ? "audioName" : "storedName") + "')),msgContent)" :
            std::string("msgContent")) + "=?";
    if (exists("SELECT 1 FROM chatrecord r WHERE r.sendUserId=? AND r.receiveId=? AND " +
               match + " AND NOT EXISTS (SELECT 1 FROM private_chat_history_visibility v "
               "WHERE v.conversationId=CONVERT(r.sessionId USING utf8mb4) COLLATE utf8mb4_unicode_ci "
               "AND v.userId=? AND v.deletedThroughRecordId>=r.id)", {owner,actor,target,actor}))
        return true;
    if (exists("SELECT 1 FROM groupMessage g JOIN groupMember gm ON gm.groupId=g.groupId "
               "WHERE gm.userId=? AND gm.isQuit=0 AND g.senderId=? AND g.isDeleted=0 AND " +
               match, {actor,owner,target})) return true;
    if (type != 2 && type != 4) return false;

    if (exists("SELECT 1 FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) "
               "OR (blockerUserName=? AND blockedUserName=?)", {actor,owner,owner,actor}))
        return false;
    // Match one complete URL parameter, including historical origins and tokens.
    const std::string param = type == 2 ? "imageName" : "videoName";
    auto reference = [&](const std::string& column) {
        return "LOCATE(BINARY CONCAT('&" + param + "=',?,'&'),"
               "BINARY CONCAT('&',SUBSTRING_INDEX(" + column + ",'?',-1),'&'))>0";
    };
    if (type == 2 && exists("SELECT 1 FROM userSpace WHERE ownerUserName=? AND "
        "(BINARY coverImageUrl=? OR " + reference("coverImageUrl") + ")",{owner,name,name}))
        return true;
    if (exists("SELECT 1 FROM moment m JOIN momentMedia a ON a.momentId=m.momentId "
        "WHERE m.authorUserName=? AND m.status=0 AND (m.visibility=0 OR (m.visibility=1 AND "
        "EXISTS (SELECT 1 FROM friendrelation f WHERE f.status=1 AND "
        "((f.fromUserId=? AND f.toUserId=m.authorUserName) OR "
        "(f.toUserId=? AND f.fromUserId=m.authorUserName))))) AND (" +
        reference("a.mediaUrl")+" OR "+reference("a.thumbnailUrl")+")",
        {owner,actor,actor,name,name})) return true;
    if (type != 2) return false;
    return exists("SELECT 1 FROM merchantReviewComment c JOIN merchantReviewEntry e ON "
        "e.entryId=c.entryId WHERE c.userName=? AND c.status=0 AND e.status=0 AND BINARY c.imageName=?",
        {owner,name}) ||
        exists("SELECT 1 FROM merchantReviewEntry WHERE ownerUserName=? AND status=0 "
               "AND IF(JSON_VALID(imageUrlsJson),JSON_CONTAINS(imageUrlsJson, "
               "JSON_OBJECT('ownerId',?,'imageName',?)),0)", {owner,owner,name});
}
