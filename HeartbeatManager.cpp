#include "HeartbeatManager.h"
#include "ChatManageController.h"
#include "SingleNode.h"
#include "UserInfoDao.h"

HeartbeatManager& HeartbeatManager::GetInstance()
{
    static HeartbeatManager instance;
    return instance;
}

void HeartbeatManager::checkHeartbeatTimeout()
{
    // Recheck expiry while holding the same lock used to replace the socket.
    for (int i=0;i<1024;++i) {
        std::string user;
        {
            std::lock_guard<std::mutex> guard(connMutex);
            user = GetInstance().oldestExpired();
        }
        if (user.empty()) break;
        ChatWSServer::closeConnectionByUser(user,false,true);
    }
}

// Called by a single dedicated loop. Write in batches and keep newer changes
// queued while the database is busy, including reconnects under the same name.
void HeartbeatManager::flush()
{
    Changes batch;
    {
        std::lock_guard<std::mutex> guard(connMutex);
        batch = GetInstance().takeChanges(256);
    }
    if (batch.empty()) return;
    try {
        std::vector<std::string> online, offline;
        for (const auto& entry : batch)
            (entry.second ? online : offline).push_back(entry.first);
        UserInfoDao::updatePresence(online,true);
        UserInfoDao::updatePresence(offline,false);
    } catch (...) {
        ++single_node::stats.presenceRetries;
        std::lock_guard<std::mutex> guard(connMutex);
        GetInstance().retry(batch);
        return;
    }
    for (const auto& item : batch) {
        try { ChatWSServer::broadcastPresence(item.first,item.second); }
        catch (...) { LOG_WARN << "Presence broadcast failed"; }
    }
}
