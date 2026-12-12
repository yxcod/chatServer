#pragma once
#include <drogon/HttpController.h>

class GameHistoryController : public drogon::HttpController<GameHistoryController>
{
public:
    METHOD_LIST_BEGIN
        ADD_METHOD_TO(GameHistoryController::sync, "/api/games/history/sync", drogon::Post);
    METHOD_LIST_END
    void sync(const drogon::HttpRequestPtr& request,
              std::function<void(const drogon::HttpResponsePtr&)>&& callback);
};
