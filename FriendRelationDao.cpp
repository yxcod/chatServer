#include "FriendRelationDao.h"
#include "UserInfoDao.h"

namespace
{
void readOptionalFriendRegion(sql::ResultSet& result, UserInfo& userInfo)
{
    try
    {
        userInfo.setRegion(result.getString("region"));
    }
    catch (const std::exception& error)
    {
        userInfo.setRegion("");
        Logger::GetInstance().error(
            std::string("Friend region is unavailable; apply sql/user_profile_region.sql: ") +
            error.what());
    }
}
}

FriendRelationDao::FriendRelationDao()
{
}

void FriendRelationDao::getAllFriendWithUserId(const std::string& userId, const int& state,
    std::vector<UserInfo>& userInfoList, std::unordered_map<std::string, std::string>* remarks) const
{
    std::string selectSql =
        "SELECT a.*,COALESCE(CASE WHEN b.toUserId=a.userName THEN b.toRemark ELSE b.fromRemark END,'') "
        "AS viewerRemark FROM userinfo a "
        "JOIN friendrelation b "
        "  ON (b.fromUserId = ? AND a.userName = b.toUserId) "
        "  OR (b.toUserId = ? AND a.userName = b.fromUserId) "
        "WHERE b.status = ? AND a.userName != ? "
        "AND NOT EXISTS (SELECT 1 FROM userBlock x WHERE x.blockerUserName=? AND x.blockedUserName=a.userName) "
        "AND NOT EXISTS (SELECT 1 FROM userBlock x WHERE x.blockerUserName=a.userName AND x.blockedUserName=?)";

    auto con = Logger::GetInstance().createConnection();

    std::vector<UserInfo> userInfoVector;
    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(con->prepareStatement(selectSql));
        pstmt->setString(1, userId);
        pstmt->setString(2, userId);
        pstmt->setUInt(3, state);
        pstmt->setString(4, userId);
        pstmt->setString(5, userId);
        pstmt->setString(6, userId);

        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());
        while (res->next())
        {
            UserInfo userInfo;
            userInfo.setUserId(res->getUInt64("userId"));
            userInfo.setUserAccount(res->getString("userName"));
            userInfo.setNickName(res->getString("nickName"));
            userInfo.setAvatar(res->getString("avatar"));
            userInfo.setGender(res->getUInt("gender"));
            readOptionalFriendRegion(*res, userInfo);
            userInfo.setSignature(res->getString("signature"));
            userInfo.setCreateTime(res->getUInt64("createTime"));
            userInfo.setState(res->getUInt("state"));
            userInfo.setModifyTime(res->getUInt64("modifyTime"));
            if (remarks) (*remarks)[userInfo.getUserAccount()] = res->getString("viewerRemark").asStdString();
            userInfoVector.push_back(userInfo);
        }
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Failed to load friend list for ") + userId + ": " + error.what());
    }
    catch (...)
    {
        Logger::GetInstance().error(
            std::string("Failed to load friend list for ") + userId + ": unknown exception");
    }

    userInfoList = std::move(userInfoVector);
    return;
}

int FriendRelationDao::insertFriendApply(const FriendRelation& friendRelation) const
{
    auto con = Logger::GetInstance().createConnection();
    if (!con)
    {
        Logger::GetInstance().error(
            "Failed to save friend application: database connection is null");
        return 0;
    }

    // Lock every historical row for this unordered pair. Older databases can
    // contain both A->B and B->A rows; selecting an arbitrary row and flipping
    // its direction may violate a directional unique key when a deleted row is
    // reused. Prefer the newest row that already has the requested direction.
    try
    {
        con->setAutoCommit(false);
        std::unique_ptr<sql::PreparedStatement> checkStmt(
            con->prepareStatement(
                "SELECT id, fromUserId, toUserId, status "
                "FROM friendrelation "
                "WHERE (fromUserId = ? AND toUserId = ?) "
                "   OR (fromUserId = ? AND toUserId = ?) "
                "ORDER BY updateTime DESC, id DESC FOR UPDATE"));
        checkStmt->setString(1, friendRelation.getFromUserId());
        checkStmt->setString(2, friendRelation.getToUserId());
        checkStmt->setString(3, friendRelation.getToUserId());
        checkStmt->setString(4, friendRelation.getFromUserId());

        uint64_t directedRelationId = 0;
        uint64_t reverseRelationId = 0;
        int newestPendingDirection = 0;
        std::unique_ptr<sql::ResultSet> res(checkStmt->executeQuery());
        while (res->next())
        {
            const unsigned int existingStatus = res->getUInt("status");
            if (existingStatus == static_cast<unsigned int>(
                    FriendRelation::RelationStatus::ACCEPTED))
            {
                res.reset();
                con->rollback();
                con->setAutoCommit(true);
                return -2;
            }

            const uint64_t relationId = res->getUInt64("id");
            const std::string rowFromUserId = res->getString("fromUserId");
            const std::string rowToUserId = res->getString("toUserId");
            const bool sameDirection =
                rowFromUserId == friendRelation.getFromUserId() &&
                rowToUserId == friendRelation.getToUserId();
            if (sameDirection && directedRelationId == 0)
            {
                directedRelationId = relationId;
            }
            else if (!sameDirection && reverseRelationId == 0)
            {
                reverseRelationId = relationId;
            }
            if (newestPendingDirection == 0 &&
                existingStatus == static_cast<unsigned int>(
                    FriendRelation::RelationStatus::PENDING))
            {
                newestPendingDirection = sameDirection ? 1 : -1;
            }
        }
        res.reset();

        if (newestPendingDirection < 0)
        {
            con->rollback();
            con->setAutoCommit(true);
            return -3;
        }

        const uint64_t reusableRelationId = directedRelationId != 0
            ? directedRelationId : reverseRelationId;
        int affectedRows = 0;
        if (reusableRelationId != 0)
        {
            const std::string updateSql =
                "UPDATE friendrelation SET fromUserId = ?, toUserId = ?, "
                "status = ?, fromRemark = ?, toRemark = ?, applyMsg = ?, "
                "source = ?, createTime = ?, updateTime = ? WHERE id = ?";
            std::unique_ptr<sql::PreparedStatement> updateStmt(
                con->prepareStatement(updateSql));
            updateStmt->setString(1, friendRelation.getFromUserId());
            updateStmt->setString(2, friendRelation.getToUserId());
            updateStmt->setInt(3, 0); // 0 = 待验证
            updateStmt->setString(4, friendRelation.getFromRemark());
            updateStmt->setString(5, friendRelation.getToRemark());
            updateStmt->setString(6, friendRelation.getApplyMsg());
            updateStmt->setString(7, friendRelation.getSource());
            updateStmt->setUInt64(8, friendRelation.getCreateTime());
            updateStmt->setUInt64(9, friendRelation.getUpdateTime());
            updateStmt->setUInt64(10, reusableRelationId);
            affectedRows = updateStmt->executeUpdate();
        }
        else
        {
            const std::string insertSql =
                "INSERT INTO friendrelation "
                "(fromUserId, toUserId, status, fromRemark, toRemark, source, "
                "applyMsg, createTime, updateTime) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)";
            std::unique_ptr<sql::PreparedStatement> insertStmt(
                con->prepareStatement(insertSql));
            insertStmt->setString(1, friendRelation.getFromUserId());
            insertStmt->setString(2, friendRelation.getToUserId());
            insertStmt->setInt(3, static_cast<int>(
                FriendRelation::RelationStatus::PENDING));
            insertStmt->setString(4, friendRelation.getFromRemark());
            insertStmt->setString(5, friendRelation.getToRemark());
            insertStmt->setString(6, friendRelation.getSource());
            insertStmt->setString(7, friendRelation.getApplyMsg());
            insertStmt->setUInt64(8, friendRelation.getCreateTime());
            insertStmt->setUInt64(9, friendRelation.getUpdateTime());
            affectedRows = insertStmt->executeUpdate();
        }

        if (affectedRows <= 0)
        {
            con->rollback();
            con->setAutoCommit(true);
            return 0;
        }
        con->commit();
        con->setAutoCommit(true);
        return affectedRows;
    }
    catch (const std::exception& error)
    {
        try
        {
            con->rollback();
            con->setAutoCommit(true);
        }
        catch (...)
        {
        }
        Logger::GetInstance().error(
            std::string("Failed to save friend application for pair ") +
            friendRelation.getFromUserId() + " -> " +
            friendRelation.getToUserId() + ": " + error.what());
        return 0;
    }
    catch (...)
    {
        try
        {
            con->rollback();
            con->setAutoCommit(true);
        }
        catch (...)
        {
        }
        Logger::GetInstance().error(
            "Failed to save friend application: unknown database error");
        return 0;
    }
}

int FriendRelationDao::updateFriendApplyStatus(const int& relationId, const int& state) const
{
    if (state != static_cast<int>(FriendRelation::RelationStatus::ACCEPTED) &&
        state != static_cast<int>(FriendRelation::RelationStatus::REJECTED))
    {
        return 0;
    }

    const uint64_t now = Logger::GetInstance().getcurrentTime();
    const uint64_t expiryWindow = 3ULL * 24ULL * 60ULL * 60ULL * 1000ULL;
    const uint64_t cutoff = now > expiryWindow ? now - expiryWindow : 0;
    std::string updateSql =
        "UPDATE friendrelation SET status = ?, updateTime = ? "
        "WHERE id = ? AND status = 0 AND createTime >= ?";

    auto con = Logger::GetInstance().createConnection();

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(updateSql));
        pstmt->setInt(1, state);
        pstmt->setUInt64(2, now);
        pstmt->setInt(3, relationId);
        pstmt->setUInt64(4, cutoff);
        return pstmt->executeUpdate();
    }
    catch (...)
    {
        return 0;
    }
}

int FriendRelationDao::deleteExpiredFriendApply(
    uint64_t relationId, const std::string& userId) const
{
    try
    {
        auto con = Logger::GetInstance().createConnection();
        std::unique_ptr<sql::PreparedStatement> pstmt(con->prepareStatement(
            "DELETE FROM friendrelation WHERE id = ? AND status = 6 "
            "AND (fromUserId = ? OR toUserId = ?)"));
        pstmt->setUInt64(1, relationId);
        pstmt->setString(2, userId);
        pstmt->setString(3, userId);
        return pstmt->executeUpdate();
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Failed to delete expired friend application: ") +
            error.what());
        return 0;
    }
}

int FriendRelationDao::deleteFriendRelation(const std::string& userId1, const std::string& userId2) const
{
    std::string updateSql =
        "UPDATE friendrelation "
        "SET status = ?, updateTime = ? "
        "WHERE (fromUserId = ? AND toUserId = ?) "
        "   OR (fromUserId = ? AND toUserId = ?);";

    auto con = Logger::GetInstance().createConnection();
    const uint64_t now = Logger::GetInstance().getcurrentTime();

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(updateSql));
        pstmt->setInt(1, 5);      // status = 5 删除
        pstmt->setUInt64(2, now); // 更新时间
        pstmt->setString(3, userId1);
        pstmt->setString(4, userId2);
        pstmt->setString(5, userId2);
        pstmt->setString(6, userId1);
        return pstmt->executeUpdate();
    }
    catch (...)
    {
        return 0;
    }
}

std::vector<FriendRelation> FriendRelationDao::getFriendApplyListForUser(
    const std::string& userId, const uint64_t& nowTs) const
{
    std::vector<FriendRelation> relations;
    const uint64_t expiryWindow = 3ULL * 24ULL * 60ULL * 60ULL * 1000ULL;
    const uint64_t cutoff = nowTs > expiryWindow ? nowTs - expiryWindow : 0;

    try
    {
        auto con = Logger::GetInstance().createConnection();
        std::unique_ptr<sql::PreparedStatement> expireStmt(
            con->prepareStatement(
                "UPDATE friendrelation SET status = 6, updateTime = ? "
                "WHERE (fromUserId = ? OR toUserId = ?) "
                "AND status = 0 AND createTime < ?"));
        expireStmt->setUInt64(1, nowTs);
        expireStmt->setString(2, userId);
        expireStmt->setString(3, userId);
        expireStmt->setUInt64(4, cutoff);
        expireStmt->executeUpdate();

        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(
                "SELECT * FROM friendrelation "
                "WHERE (fromUserId = ? OR toUserId = ?) "
                "AND status IN (0, 6) "
                "ORDER BY updateTime DESC, id DESC LIMIT 100"));
        pstmt->setString(1, userId);
        pstmt->setString(2, userId);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());

        while (res->next())
        {
            FriendRelation relation;
            relation.setId(res->getUInt64("id"));
            relation.setFromUserId(res->getString("fromUserId"));
            relation.setToUserId(res->getString("toUserId"));
            relation.setStatus(static_cast<uint8_t>(res->getUInt("status")));
            relation.setFromRemark(res->getString("fromRemark"));
            relation.setToRemark(res->getString("toRemark"));
            relation.setSource(res->getString("source"));
            relation.setApplyMsg(res->getString("applyMsg"));
            relation.setCreateTime(res->getUInt64("createTime"));
            relation.setUpdateTime(res->getUInt64("updateTime"));
            relations.push_back(relation);
        }
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Failed to load friend applications: ") + error.what());
    }
    return relations;
}

FriendRelation FriendRelationDao::getFriendRelationById(uint64_t relationId) const
{
    FriendRelation relation;
    try
    {
        auto con = Logger::GetInstance().createConnection();
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement("SELECT * FROM friendrelation WHERE id = ? LIMIT 1"));
        pstmt->setUInt64(1, relationId);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());
        if (!res->next()) return relation;
        relation.setId(res->getUInt64("id"));
        relation.setFromUserId(res->getString("fromUserId"));
        relation.setToUserId(res->getString("toUserId"));
        relation.setStatus(static_cast<uint8_t>(res->getUInt("status")));
        relation.setFromRemark(res->getString("fromRemark"));
        relation.setToRemark(res->getString("toRemark"));
        relation.setSource(res->getString("source"));
        relation.setApplyMsg(res->getString("applyMsg"));
        relation.setCreateTime(res->getUInt64("createTime"));
        relation.setUpdateTime(res->getUInt64("updateTime"));
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Failed to load friend application by id: ") + error.what());
    }
    return relation;
}

FriendRelation FriendRelationDao::getDirectedFriendRelation(
    const std::string& fromUserId, const std::string& toUserId) const
{
    FriendRelation relation;
    try
    {
        auto con = Logger::GetInstance().createConnection();
        std::unique_ptr<sql::PreparedStatement> pstmt(con->prepareStatement(
            "SELECT * FROM friendrelation WHERE fromUserId = ? AND toUserId = ? "
            "ORDER BY updateTime DESC, id DESC LIMIT 1"));
        pstmt->setString(1, fromUserId);
        pstmt->setString(2, toUserId);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());
        if (!res->next()) return relation;
        relation.setId(res->getUInt64("id"));
        relation.setFromUserId(res->getString("fromUserId"));
        relation.setToUserId(res->getString("toUserId"));
        relation.setStatus(static_cast<uint8_t>(res->getUInt("status")));
        relation.setFromRemark(res->getString("fromRemark"));
        relation.setToRemark(res->getString("toRemark"));
        relation.setSource(res->getString("source"));
        relation.setApplyMsg(res->getString("applyMsg"));
        relation.setCreateTime(res->getUInt64("createTime"));
        relation.setUpdateTime(res->getUInt64("updateTime"));
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Failed to load directed friend application: ") + error.what());
    }
    return relation;
}

FriendRelation FriendRelationDao::getFriendRelation(const std::string& userId1, const std::string& userId2) const
{
    FriendRelation relation;

    std::string selectSql =
        "SELECT * FROM friendrelation "
        "WHERE (fromUserId = ? AND toUserId = ?) "
        "   OR (fromUserId = ? AND toUserId = ?) "
        "ORDER BY updateTime DESC, id DESC LIMIT 1";

    auto con = Logger::GetInstance().createConnection();

    std::unique_ptr<sql::ResultSet> res;

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(selectSql));
        pstmt->setString(1, userId1);
        pstmt->setString(2, userId2);
        pstmt->setString(3, userId2);
        pstmt->setString(4, userId1);

        res.reset(pstmt->executeQuery());
        if (res->next())
        {
            relation.setId(res->getUInt64("id"));
            relation.setFromUserId(res->getString("fromUserId"));
            relation.setToUserId(res->getString("toUserId"));
            relation.setStatus(static_cast<uint8_t>(res->getUInt("status")));
            relation.setFromRemark(res->getString("fromRemark"));
            relation.setToRemark(res->getString("toRemark"));
            relation.setSource(res->getString("source"));
            relation.setApplyMsg(res->getString("applyMsg"));
            relation.setCreateTime(res->getUInt64("createTime"));
            relation.setUpdateTime(res->getUInt64("updateTime"));
        }
    }
    catch (...)
    {
        return relation;
    }

    return relation;
}

bool FriendRelationDao::hasAcceptedRelation(const std::string& userId1, const std::string& userId2) const
{
    if (userId1.empty() || userId2.empty() || userId1 == userId2)
    {
        return false;
    }

    const std::string selectSql =
        "SELECT 1 FROM friendrelation "
        "WHERE ((fromUserId = ? AND toUserId = ?) "
        "    OR (fromUserId = ? AND toUserId = ?)) "
        "  AND status = ? "
        "  AND NOT EXISTS (SELECT 1 FROM userBlock WHERE blockerUserName=? AND blockedUserName=?) "
        "  AND NOT EXISTS (SELECT 1 FROM userBlock WHERE blockerUserName=? AND blockedUserName=?) "
        "LIMIT 1";

    try
    {
        auto con = Logger::GetInstance().createConnection();
        if (!con)
        {
            Logger::GetInstance().error("Unable to verify friend relation: database connection is null");
            return false;
        }

        std::unique_ptr<sql::PreparedStatement> pstmt(con->prepareStatement(selectSql));
        pstmt->setString(1, userId1);
        pstmt->setString(2, userId2);
        pstmt->setString(3, userId2);
        pstmt->setString(4, userId1);
        pstmt->setUInt(5, static_cast<unsigned int>(FriendRelation::RelationStatus::ACCEPTED));
        pstmt->setString(6, userId1);
        pstmt->setString(7, userId2);
        pstmt->setString(8, userId2);
        pstmt->setString(9, userId1);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());
        return res && res->next();
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Unable to verify friend relation: ") + error.what());
    }
    catch (...)
    {
        Logger::GetInstance().error("Unable to verify friend relation: unknown exception");
    }
    return false;
}

std::string FriendRelationDao::getFriendRemark(const std::string& userId1, const std::string& userId2) const
{
    std::string remark;

    std::string selectSql =
        "SELECT CASE "
        "         WHEN fromUserId = ? AND toUserId = ? THEN toRemark "
        "         WHEN fromUserId = ? AND toUserId = ? THEN fromRemark "
        "       END AS remark "
        "FROM friendrelation "
        "WHERE (fromUserId = ? AND toUserId = ?) "
        "   OR (fromUserId = ? AND toUserId = ?) "
        "LIMIT 1";

    auto con = Logger::GetInstance().createConnection();

    std::unique_ptr<sql::ResultSet> res;

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(selectSql));
        // CASE 部分参数
        pstmt->setString(1, userId1);
        pstmt->setString(2, userId2);
        pstmt->setString(3, userId2);
        pstmt->setString(4, userId1);
        // WHERE 部分参数
        pstmt->setString(5, userId1);
        pstmt->setString(6, userId2);
        pstmt->setString(7, userId2);
        pstmt->setString(8, userId1);

        res.reset(pstmt->executeQuery());
        if (res->next())
        {
            remark = res->getString("remark");
        }
    }
    catch (...)
    {
        return remark;
    }

    return remark;
}

int FriendRelationDao::updateFriendRemark(const std::string& userId1, const std::string& userId2, const std::string& remark) const
{
    // updateTime records the request decision, not edits to a display name.
    const std::string updateSql =
        "UPDATE friendrelation SET "
        "toRemark = CASE WHEN fromUserId = ? THEN ? ELSE toRemark END, "
        "fromRemark = CASE WHEN toUserId = ? THEN ? ELSE fromRemark END "
        "WHERE status = 1 AND ((fromUserId = ? AND toUserId = ?) "
        "OR (fromUserId = ? AND toUserId = ?))";

    auto con = Logger::GetInstance().createConnection();

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(updateSql));
        pstmt->setString(1, userId1);
        pstmt->setString(2, remark);
        pstmt->setString(3, userId1);
        pstmt->setString(4, remark);
        pstmt->setString(5, userId1);
        pstmt->setString(6, userId2);
        pstmt->setString(7, userId2);
        pstmt->setString(8, userId1);

        return pstmt->executeUpdate();
    }
    catch (...)
    {
        return 0;
    }
}

std::vector<FriendRelation> FriendRelationDao::getRecentFriendApplyByUser(const std::string& userName, const uint64_t& nowTs) const
{
    std::vector<FriendRelation> relations;

    const uint64_t recentWindow = 3ULL * 24ULL * 60ULL * 60ULL * 1000ULL;
    const uint64_t cutoff = nowTs > recentWindow ? nowTs - recentWindow : 0;

    // Old versions also advanced updateTime on remark changes. Recover the
    // original acceptance from the automatic verification for this request.
    // A decision cannot occur later than the 72-hour request lifetime.
    const uint64_t earliestRequest = cutoff > recentWindow ? cutoff - recentWindow : 0;
    const std::string selectSql = R"SQL(
        SELECT * FROM (
            SELECT f.*, CASE WHEN f.status = 1 THEN COALESCE((
                SELECT MIN(c.sendTime) FROM chatrecord c
                WHERE c.sessionId IN (CAST(CONCAT(f.fromUserId, '_', f.toUserId) AS BINARY),
                                      CAST(CONCAT(f.toUserId, '_', f.fromUserId) AS BINARY))
                  AND c.sendUserId = CAST(f.fromUserId AS BINARY)
                  AND c.receiveId = CAST(f.toUserId AS BINARY)
                  AND c.receiveType = 1 AND c.msgType = 1
                  AND c.sendTime >= f.createTime AND c.sendTime < f.updateTime
                  AND (c.extendInfo LIKE '%"kind":"friend_verification"%'
                       OR (c.extendInfo IN ('{"ex":1}', '{"ex": 1}')
                           AND c.msgContent LIKE '%"kind":"friend_verification"%'))
            ), f.updateTime) ELSE f.updateTime END AS eventTime
            FROM friendrelation f
            WHERE (f.fromUserId = ? OR f.toUserId = ?) AND f.status IN (1, 2)
              AND f.createTime >= ? AND f.updateTime > ?
        ) events
        WHERE eventTime > ? AND eventTime <= ?
          AND eventTime BETWEEN createTime AND createTime + ?
        ORDER BY eventTime DESC, id DESC LIMIT 50
    )SQL";

    auto con = Logger::GetInstance().createConnection();

    std::unique_ptr<sql::ResultSet> res;

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(selectSql));
        pstmt->setString(1, userName);
        pstmt->setString(2, userName);
        pstmt->setUInt64(3, earliestRequest);
        pstmt->setUInt64(4, cutoff);
        pstmt->setUInt64(5, cutoff);
        pstmt->setUInt64(6, nowTs);
        pstmt->setUInt64(7, recentWindow);

        res.reset(pstmt->executeQuery());
        while (res->next())
        {
            FriendRelation relation;
            relation.setId(res->getUInt64("id"));
            relation.setFromUserId(res->getString("fromUserId"));
            relation.setToUserId(res->getString("toUserId"));
            relation.setStatus(static_cast<uint8_t>(res->getUInt("status")));
            relation.setFromRemark(res->getString("fromRemark"));
            relation.setToRemark(res->getString("toRemark"));
            relation.setSource(res->getString("source"));
            relation.setApplyMsg(res->getString("applyMsg"));
            relation.setCreateTime(res->getUInt64("createTime"));
            relation.setUpdateTime(res->getUInt64("eventTime"));

            relations.push_back(relation);
        }
    }
    catch (...)
    {
        return relations;
    }

    return relations;
}
