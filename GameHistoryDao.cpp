#include "GameHistoryDao.h"
#include "DatabaseConnectionPool.h"
#include <jdbc/cppconn/prepared_statement.h>
#include <jdbc/cppconn/resultset.h>
#include <memory>
#include <stdexcept>

namespace
{
using Statement = std::unique_ptr<sql::PreparedStatement>;
using Result = std::unique_ptr<sql::ResultSet>;

void removeRows(sql::Connection& db, const std::string& owner,
                const std::string& game, const std::vector<std::string>& ids)
{
    if (ids.empty()) return;
    std::string query = "DELETE FROM gameHistory WHERE ownerUserName=? AND gameId=? AND matchId IN (?";
    for (std::size_t i = 1; i < ids.size(); ++i) query += ",?";
    Statement stmt(db.prepareStatement(query + ")"));
    stmt->setString(1, owner);
    stmt->setString(2, game);
    unsigned int index = 3;
    for (const auto& id : ids) stmt->setString(index++, id);
    stmt->executeUpdate();
}

void saveRows(sql::Connection& db, const std::string& owner,
              const std::string& game, const std::vector<GameHistoryModel>& records)
{
    if (records.empty()) return;
    // A local board can be reopened and settled again with a different outcome.
    // This table has only the owner/game/match primary key and no dependent rows.
    std::string query =
        "REPLACE INTO gameHistory (ownerUserName,gameId,matchId,endedAt,playMode,"
        "outcome,opponent,myRole,rivalRole,score,detail) VALUES ";
    for (std::size_t i = 0; i < records.size(); ++i)
    {
        if (i) query += ",";
        query += "(?,?,?,?,?,?,?,?,?,?,?)";
    }
    Statement stmt(db.prepareStatement(query));
    unsigned int index = 1;
    for (const auto& item : records)
    {
        stmt->setString(index++, owner);
        stmt->setString(index++, game);
        stmt->setString(index++, item.matchId);
        stmt->setUInt64(index++, item.endedAt);
        stmt->setString(index++, item.playMode);
        stmt->setString(index++, item.outcome);
        stmt->setString(index++, item.opponent);
        stmt->setString(index++, item.myRole);
        stmt->setString(index++, item.rivalRole);
        stmt->setString(index++, item.score);
        stmt->setString(index++, item.detail);
    }
    stmt->executeUpdate();
}

std::vector<GameHistoryModel> recent(sql::Connection& db, const std::string& owner,
                                     const std::string& game)
{
    Statement stmt(db.prepareStatement(
        "SELECT ownerUserName,gameId,matchId,endedAt,playMode,outcome,opponent,"
        "myRole,rivalRole,score,detail FROM gameHistory WHERE ownerUserName=? "
        "AND gameId=? ORDER BY endedAt DESC,matchId DESC LIMIT ?"));
    stmt->setString(1, owner);
    stmt->setString(2, game);
    stmt->setUInt(3, GameHistoryDao::limit);
    Result rows(stmt->executeQuery());
    std::vector<GameHistoryModel> items;
    while (rows->next())
    {
        GameHistoryModel item;
        item.ownerUserName = rows->getString("ownerUserName").asStdString();
        item.gameId = rows->getString("gameId").asStdString();
        item.matchId = rows->getString("matchId").asStdString();
        item.endedAt = rows->getUInt64("endedAt");
        item.playMode = rows->getString("playMode").asStdString();
        item.outcome = rows->getString("outcome").asStdString();
        item.opponent = rows->getString("opponent").asStdString();
        item.myRole = rows->getString("myRole").asStdString();
        item.rivalRole = rows->getString("rivalRole").asStdString();
        item.score = rows->getString("score").asStdString();
        item.detail = rows->getString("detail").asStdString();
        items.push_back(std::move(item));
    }
    return items;
}
}

std::vector<GameHistoryModel> GameHistoryDao::sync(
    const std::string& owner, const std::string& game,
    const std::vector<GameHistoryModel>& records,
    const std::vector<std::string>& removed) const
{
    auto db = DatabaseConnectionPool::instance().acquire();
    if (records.empty() && removed.empty()) return recent(*db, owner, game);

    db->setAutoCommit(false);
    try
    {
        // Serialize writes with each other and with permanent account deletion.
        {
            Statement lock(db->prepareStatement(
                "SELECT 1 FROM login WHERE userAccount=? AND isBan=0 FOR UPDATE"));
            lock->setString(1, owner);
            Result account(lock->executeQuery());
            if (!account->next()) throw std::runtime_error("Account unavailable");
        }
        removeRows(*db, owner, game, removed);
        saveRows(*db, owner, game, records);
        auto items = recent(*db, owner, game);
        if (!records.empty() && items.size() == limit)
        {
            const auto& last = items.back();
            Statement trim(db->prepareStatement(
                "DELETE FROM gameHistory WHERE ownerUserName=? AND gameId=? "
                "AND (endedAt < ? OR (endedAt = ? AND matchId < ?))"));
            trim->setString(1, owner);
            trim->setString(2, game);
            trim->setUInt64(3, last.endedAt);
            trim->setUInt64(4, last.endedAt);
            trim->setString(5, last.matchId);
            trim->executeUpdate();
        }
        db->commit();
        db->setAutoCommit(true);
        return items;
    }
    catch (...)
    {
        db->rollback();
        db->setAutoCommit(true);
        throw;
    }
}
