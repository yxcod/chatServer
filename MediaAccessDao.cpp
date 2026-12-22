#include "MediaAccessDao.h"
#include "AccessPolicy.h"
#include "Logger.h"
#include <utility>
#include <vector>
#include <initializer_list>

namespace {
// One prepared statement per lookup stage. Keep the parameters next to the
// predicate they belong to. No client-supplied text is interpolated into SQL.
struct Predicate {
    std::string sql;
    std::vector<std::string> args;
};

Predicate either(Predicate first, const Predicate& second) {
    first.sql = "CASE WHEN " + first.sql + " THEN 1 ELSE " + second.sql + " END";
    first.args.insert(first.args.end(), second.args.begin(), second.args.end());
    return first;
}

Predicate exists(std::string query, std::initializer_list<std::string> values) {
    return {"EXISTS (" + query + ")", values};
}

// A modern filename is a search hint only. Never authorize by a parsed id.
// A miss must still check historical records and forwarded attachments.
std::string destinationHint(const std::string& owner, const std::string& target) {
    const auto prefix = owner + "_";
    if (target.compare(0, prefix.size(), prefix) != 0) return {};
    const auto dot = target.rfind('.');
    const auto split = target.rfind('_', dot);
    if (dot == std::string::npos || split == std::string::npos ||
        split <= prefix.size() || !access_policy::groupNumber(
            std::string_view(target).substr(split+1, dot-split-1))) return {};
    return target.substr(prefix.size(), split-prefix.size());
}
}

bool MediaAccessDao::mayRead(const std::string& actor, const std::string& owner,
                             const std::string& name, int type) const {
    if (actor.empty() || !access_policy::safeSegment(owner) ||
        !access_policy::safeSegment(name) || type < 2 || type > 5) return false;
    if (actor == owner) return true;
    auto con = Logger::GetInstance().createConnection();
    if (!con) return false;
    auto check = [&](const Predicate& predicate) {
        std::unique_ptr<sql::PreparedStatement> stmt(
            con->prepareStatement("SELECT " + predicate.sql));
        unsigned i = 0;
        for (const auto& arg : predicate.args) stmt->setString(++i, arg);
        std::unique_ptr<sql::ResultSet> rows(stmt->executeQuery());
        return rows && rows->next() && rows->getUInt(1) == 1;
    };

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
    auto direct = [&] {
        return exists("SELECT 1 FROM chatrecord r WHERE r.sendUserId=? AND r.receiveId=? AND " +
            match + " AND NOT EXISTS (SELECT 1 FROM private_chat_history_visibility v "
            "WHERE v.conversationId=CONVERT(r.sessionId USING utf8mb4) COLLATE utf8mb4_unicode_ci "
            "AND v.userId=? AND v.deletedThroughRecordId>=r.id)", {owner,actor,target,actor});
    };
    auto group = [&](const std::string& id) {
        auto p = exists("SELECT 1 FROM groupMessage g JOIN groupMember gm ON gm.groupId=g.groupId "
            "WHERE gm.userId=? AND gm.isQuit=0 AND g.senderId=? AND g.isDeleted=0 AND " +
            match + (id.empty() ? "" : " AND g.groupId=?"), {actor,owner,target});
        if (!id.empty()) p.args.push_back(id);
        return p;
    };
    auto avatar = [&] {
        auto user = exists("SELECT 1 FROM userinfo WHERE userName=? AND BINARY avatar=?",
                           {owner,name});
        if (access_policy::groupNumber(owner) && name.rfind("head_",0)==0)
            return either(std::move(user),exists(
                "SELECT 1 FROM groupChat g JOIN groupMember gm ON gm.groupId=g.groupId "
                "WHERE g.groupId=? AND BINARY g.groupAvatar=? AND gm.userId=? AND gm.isQuit=0",
                {owner,name,actor}));
        return user;
    };

    // Block rules apply only to space, moment and merchant grants. They must
    // not mask a separate, valid message or avatar grant for the same file.
    auto social = [&](Predicate p) {
        auto allowed = exists("SELECT 1 FROM userBlock WHERE (blockerUserName=? AND blockedUserName=?) "
            "OR (blockerUserName=? AND blockedUserName=?)", {actor,owner,owner,actor});
        allowed.sql = "CASE WHEN " + allowed.sql + " THEN 0 ELSE " + p.sql + " END";
        allowed.args.insert(allowed.args.end(),p.args.begin(),p.args.end());
        return allowed;
    };
    const std::string param = type == 2 ? "imageName" : "videoName";
    auto reference = [&](const std::string& column) {
        return "LOCATE(BINARY CONCAT('&" + param + "=',?,'&'),"
               "BINARY CONCAT('&',SUBSTRING_INDEX(" + column + ",'?',-1),'&'))>0";
    };
    auto space = [&] {
        return exists("SELECT 1 FROM userSpace WHERE ownerUserName=? AND "
            "(BINARY coverImageUrl=? OR " + reference("coverImageUrl") + ")", {owner,name,name});
    };
    auto moment = [&] {
        return exists("SELECT 1 FROM moment m JOIN momentMedia a ON a.momentId=m.momentId "
            "WHERE m.authorUserName=? AND m.status=0 AND (m.visibility=0 OR (m.visibility=1 AND "
            "EXISTS (SELECT 1 FROM friendrelation f WHERE f.status=1 AND "
            "((f.fromUserId=? AND f.toUserId=m.authorUserName) OR "
            "(f.toUserId=? AND f.fromUserId=m.authorUserName))))) AND (" +
            reference("a.mediaUrl")+" OR "+reference("a.thumbnailUrl")+")",
            {owner,actor,actor,name,name});
    };
    auto merchant = [&] {
        return either(exists("SELECT 1 FROM merchantReviewComment c JOIN merchantReviewEntry e ON "
            "e.entryId=c.entryId WHERE c.userName=? AND c.status=0 AND e.status=0 AND BINARY c.imageName=?",
            {owner,name}), exists("SELECT 1 FROM merchantReviewEntry WHERE ownerUserName=? AND status=0 "
            "AND (IF(JSON_VALID(uploadedImagesJson),JSON_CONTAINS(uploadedImagesJson, "
            "JSON_OBJECT('ownerId',?,'imageName',?)),0) OR IF(JSON_VALID(imageUrlsJson),"
            "JSON_CONTAINS(imageUrlsJson, JSON_OBJECT('ownerId',?,'imageName',?)),0))",
            {owner,owner,name,owner,name}));
    };

    const bool image = type == 2;
    const bool publicMedia = image || type == 4;
    const bool coverFirst = image && name.rfind(owner + "_space_cover_",0)==0;
    const bool momentFirst = publicMedia && name.rfind(owner + "_moment_",0)==0;
    const bool merchantFirst = image && name.rfind(owner + "_merchant_review_",0)==0;
    if (coverFirst && check(social(space()))) return true;
    if (momentFirst && check(social(moment()))) return true;
    if (merchantFirst && check(social(merchant()))) return true;

    const auto hint = destinationHint(owner, target);
    const bool directFirst = hint == actor;
    if (directFirst && check(direct())) return true;
    if (!directFirst && access_policy::groupNumber(hint) && check(group(hint))) return true;

    const bool avatarFirst = image && (name.rfind("head_",0)==0 || name == "init");
    if (avatarFirst && check(avatar())) return true;
    auto chat = directFirst ? group("") : either(direct(),group(""));
    if (image && !avatarFirst) chat = either(std::move(chat),avatar());
    if (check(chat)) return true;
    if (!publicMedia) return false;
    if (!image) return !momentFirst && check(social(moment()));

    auto remaining = coverFirst ? moment() : momentFirst ? space() : either(space(),moment());
    // Keep optional merchant columns out of older space/moment queries.
    if (check(social(std::move(remaining)))) return true;
    return !merchantFirst && check(social(merchant()));
}
