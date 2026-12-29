#pragma once
#include <drogon/HttpAppFramework.h>
#include <drogon/WebSocketConnection.h>
#include <unordered_set>
#include <json/json.h>

namespace cluster {
void installLinks();
std::shared_ptr<void> mediaAdmission();
drogon::HttpResponsePtr failure(int status);
void verifyPrivate(const Json::Value&, drogon::AdviceCallback, drogon::AdviceChainCallback);
void gameRequest(const drogon::WebSocketConnectionPtr&, const std::string&, const Json::Value&);
void gamePush(const std::unordered_set<std::string>&, const Json::Value&);
// Implemented alongside the local dispatch functions in ChatManageController.
bool checkPrivate(const std::string&,const std::string&,const std::string&,int);
void deliver(const std::unordered_set<std::string>&, const Json::Value&);
void runGame(const std::string&, const Json::Value&, const std::function<void(const Json::Value&)>&);
}
