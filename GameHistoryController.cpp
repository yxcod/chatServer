#include "GameHistoryController.h"
#include "GameHistoryService.h"
#include "UserLoginService.h"

void GameHistoryController::sync(
    const drogon::HttpRequestPtr& request,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    Json::Value body(Json::objectValue);
    try
    {
        const auto owner = UserLoginService().authenticatedAccount(request);
        if (!owner) body["code"] = 401;
        else if (request->body().size() > 512 * 1024) body["code"] = 413;
        else if (const auto input = request->getJsonObject())
            body = GameHistoryService().sync(*owner, *input);
        else body["code"] = 400;
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(std::string("Game history sync failed: ") + error.what());
        body["code"] = 500;
    }
    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
    if (body["code"] == 401) response->setStatusCode(drogon::k401Unauthorized);
    response->addHeader("Cache-Control", "no-store");
    callback(response);
}
