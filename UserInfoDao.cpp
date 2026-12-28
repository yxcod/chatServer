#include "UserInfoDao.h"
#include "Logger.h"

namespace
{
void readOptionalRegion(sql::ResultSet& result, UserInfo& userInfo)
{
    try
    {
        userInfo.setRegion(result.getString("region"));
    }
    catch (const std::exception& error)
    {
        userInfo.setRegion("");
        Logger::GetInstance().error(
            std::string("userinfo.region is unavailable; apply sql/user_profile_region.sql: ") +
            error.what());
    }
}
}

// userId, userName, nickName, avatar, gender, signature, createTime, state
UserInfoDao::UserInfoDao()
{
    userInfoKey[UserInfoValueType::userId] = "userId";
    userInfoKey[UserInfoValueType::userName] = "userName";
    userInfoKey[UserInfoValueType::nickName] = "nickName";
    userInfoKey[UserInfoValueType::avatar] = "avatar";
    userInfoKey[UserInfoValueType::gender] = "gender";
    userInfoKey[UserInfoValueType::region] = "region";
    userInfoKey[UserInfoValueType::signature] = "signature";
    userInfoKey[UserInfoValueType::createTime] = "createTime";
    userInfoKey[UserInfoValueType::state] = "state";
    userInfoKey[UserInfoValueType::all] = "*";
}

int UserInfoDao::insertUserInfo(const UserInfo& userInfo)
{
    std::string insertSql =
        "INSERT INTO userinfo "
        "(userName, nickName, avatar, gender, region, signature, createTime, state, modifyTime) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)";

    auto con = Logger::GetInstance().createConnection();

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(insertSql));
        pstmt->setString(1, userInfo.getUserAccount());
        pstmt->setString(2, userInfo.getNickName());
        pstmt->setString(3, userInfo.getAvatar());
        pstmt->setUInt(4, userInfo.getGender());
        pstmt->setString(5, userInfo.getRegion());
        pstmt->setString(6, userInfo.getSignature());
        pstmt->setUInt64(7, userInfo.getCreateTime());
        pstmt->setInt(8, userInfo.getState());
        pstmt->setUInt64(9, userInfo.getModifyTime());
        return pstmt->executeUpdate();
    }
    catch (...)
    {
        return 0;
    }
}

UserInfo UserInfoDao::getUserinfo(const std::string& userId) const
{
    std::string selectSql = "SELECT * FROM userinfo WHERE userName = ?";

    auto con = Logger::GetInstance().createConnection();
    UserInfo userInfo;

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(selectSql));
        pstmt->setString(1, userId);

        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());
        if (res->next())
        {
            userInfo.setUserId(res->getUInt64("userId"));
            userInfo.setUserAccount(res->getString("userName"));
            userInfo.setNickName(res->getString("nickName"));
            userInfo.setAvatar(res->getString("avatar"));
            userInfo.setGender(res->getUInt("gender"));
            readOptionalRegion(*res, userInfo);
            userInfo.setSignature(res->getString("signature"));
            userInfo.setCreateTime(res->getUInt64("createTime"));
            userInfo.setState(res->getUInt("state"));
            userInfo.setModifyTime(res->getUInt64("modifyTime"));
        }
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("Failed to load user info for ") + userId + ": " + error.what());
    }
    catch (...)
    {
        Logger::GetInstance().error(
            std::string("Failed to load user info for ") + userId + ": unknown exception");
    }

    return userInfo;
}

int UserInfoDao::updateUserInfo(const std::string& userId, const UserInfo& userInfo)
{
    const std::string updateSql =
        "UPDATE userinfo SET "
        "nickName = CASE WHEN ? <> '' THEN ? ELSE nickName END, "
        "avatar = CASE WHEN ? <> '' THEN ? ELSE avatar END, "
        "gender = CASE WHEN ? >= 0 THEN ? ELSE gender END, "
        "region = CASE WHEN ? <> '' THEN ? ELSE region END, "
        "signature = CASE WHEN ? <> '' THEN ? ELSE signature END, "
        "state = CASE WHEN ? <> 2 THEN ? ELSE state END, "
        "modifyTime = ? "
        "WHERE userName = ?";

    auto con = Logger::GetInstance().createConnection();

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(updateSql));

        const std::string nick = userInfo.getNickName();
        pstmt->setString(1, nick);
        pstmt->setString(2, nick);

        const std::string avatar = userInfo.getAvatar();
        pstmt->setString(3, avatar);
        pstmt->setString(4, avatar);

        const int gender = userInfo.getGender();
        pstmt->setInt(5, gender);
        pstmt->setInt(6, gender);

        const std::string region = userInfo.getRegion();
        pstmt->setString(7, region);
        pstmt->setString(8, region);

        const std::string sig = userInfo.getSignature();
        pstmt->setString(9, sig);
        pstmt->setString(10, sig);

        const unsigned int state = userInfo.getState();
        pstmt->setUInt(11, state);
        pstmt->setUInt(12, state);

        const uint64_t now = Logger::GetInstance().getcurrentTime();
        pstmt->setUInt64(13, now);

        pstmt->setString(14, userId);

        return pstmt->executeUpdate();
    }
    catch (...)
    {
        return 0;
    }
}

UserInfo UserInfoDao::getUserValueWithType(const UserInfoValueType& type, const std::string& userId) const
{
    std::string selectSql =
        "SELECT " + userInfoKey.at(type) + " FROM userinfo WHERE userName = ?";

    auto con = Logger::GetInstance().createConnection();
    UserInfo userInfo;

    try
    {
        std::unique_ptr<sql::PreparedStatement> pstmt(
            con->prepareStatement(selectSql));
        pstmt->setString(1, userId);
        std::unique_ptr<sql::ResultSet> res(pstmt->executeQuery());

        if (!res->next())
        {
            return userInfo;
        }

        switch (type)
        {
        case UserInfoValueType::userId:
            userInfo.setUserId(res->getUInt64("userId"));
            break;
        case UserInfoValueType::userName:
            userInfo.setUserAccount(res->getString("userName"));
            break;
        case UserInfoValueType::nickName:
            userInfo.setNickName(res->getString("nickName"));
            break;
        case UserInfoValueType::avatar:
            userInfo.setAvatar(res->getString("avatar"));
            break;
        case UserInfoValueType::gender:
            userInfo.setGender(res->getUInt("gender"));
            break;
        case UserInfoValueType::region:
            readOptionalRegion(*res, userInfo);
            break;
        case UserInfoValueType::signature:
            userInfo.setSignature(res->getString("signature"));
            break;
        case UserInfoValueType::createTime:
            userInfo.setCreateTime(res->getUInt64("createTime"));
            break;
        case UserInfoValueType::state:
            userInfo.setState(res->getUInt("state"));
            break;
        case UserInfoValueType::all:
            userInfo.setUserId(res->getUInt64("userId"));
            userInfo.setUserAccount(res->getString("userName"));
            userInfo.setNickName(res->getString("nickName"));
            userInfo.setAvatar(res->getString("avatar"));
            userInfo.setGender(res->getUInt("gender"));
            userInfo.setRegion(res->getString("region"));
            userInfo.setSignature(res->getString("signature"));
            userInfo.setCreateTime(res->getUInt64("createTime"));
            userInfo.setState(res->getUInt("state"));
            break;
        default:
            break;
        }
    }
    catch (...)
    {
        // 出错返回默认 userInfo
    }

    return userInfo;
}

void UserInfoDao::updatePresence(const std::vector<std::string>& users, bool online)
{
    if (users.empty()) return;
    std::string query = "UPDATE userinfo SET state=?,modifyTime=? WHERE userName IN (?";
    for (size_t i=1;i<users.size();++i) query += ",?";
    query += ")";
    auto con = Logger::GetInstance().createConnection();
    std::unique_ptr<sql::PreparedStatement> stmt(con->prepareStatement(query));
    stmt->setUInt(1,online ? 1 : 0);
    stmt->setUInt64(2,Logger::GetInstance().getcurrentTime());
    unsigned i=3;
    for (const auto& user : users) stmt->setString(i++,user);
    stmt->executeUpdate();
}
