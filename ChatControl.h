#pragma once
#include <drogon/HttpController.h>
#include <openssl/md5.h>
#include <string>
#include "ChatService.h"
#include "JwtTokenUtil.h"
using namespace drogon;
using namespace drogon::orm;

class ChatController : public HttpController<ChatController> {
public:
	METHOD_LIST_BEGIN
	ADD_METHOD_TO(ChatController::getConversions, "/api/chat/conversation", Post);
	ADD_METHOD_TO(ChatController::getUnReadMessage, "/api/chat/unReadMessage", Post);
	ADD_METHOD_TO(ChatController::getRecentChatRecords, "/api/chat/chatMessages", Post);
	ADD_METHOD_TO(ChatController::deletePrivateChatHistory, "/api/chat/deleteChatHistory", Post);
	METHOD_LIST_END
		// 获取指定用户的所有未被移除的会话列表
		void getConversions(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
		{
			auto json = req->getJsonObject();
			Logger::GetInstance().debugJson(*json);
			Json::Value response_data;
			if (!json || !json->isMember("userName")) {
				response_data["code"] = 99;
				callback(HttpResponse::newHttpJsonResponse(response_data));
				return;
			}
			ChatService chatService;
			callback(HttpResponse::newHttpJsonResponse(chatService.getConversions(*json)));


		}
	void getUnReadMessage(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		callback(privateHistoryResponse(req, true));
	}

	void getRecentChatRecords(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		callback(privateHistoryResponse(req, false));
	}

	void deletePrivateChatHistory(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("userName") ||
			!json->isMember("peerUserName") ||
			!json->isMember("conversationId"))
		{
			response_data["code"] = 99;
			response_data["msg"] = "invalid request body";
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		const auto authenticatedUser = getAuthenticatedUser(req);
		if (!authenticatedUser || *authenticatedUser != (*json)["userName"].asString())
		{
			response_data["code"] = 401;
			response_data["msg"] = "unauthorized";
			auto response = HttpResponse::newHttpJsonResponse(response_data);
			response->setStatusCode(k401Unauthorized);
			callback(response);
			return;
		}
		Logger::GetInstance().debugJson(*json);
		ChatService chatService;
		callback(HttpResponse::newHttpJsonResponse(
			chatService.deletePrivateChatHistory(*json)));
	}

private:
	static HttpResponsePtr privateHistoryResponse(const HttpRequestPtr& req, bool unreadOnly)
	{
		const auto json = req->getJsonObject();
		Json::Value result;
		if (!json || !json->isObject() || !(*json)["userName"].isString() ||
			(!unreadOnly && (!(*json)["conversationId"].isString() || !(*json)["limit"].isInt())))
		{
			result["code"] = 99;
			return HttpResponse::newHttpJsonResponse(result);
		}
		const auto user = getAuthenticatedUser(req);
		if (!user || *user != (*json)["userName"].asString())
		{
			result["code"] = 401;
			result["msg"] = "unauthorized";
			auto response = HttpResponse::newHttpJsonResponse(result);
			response->setStatusCode(k401Unauthorized);
			return response;
		}

		const std::string operation = unreadOnly ? "Private unread" : "Private history";
		try
		{
			ChatService service;
			return HttpResponse::newHttpJsonResponse(unreadOnly
				? service.getunReadMessage(*json) : service.getRecentChatRecords(*json));
		}
		catch (const sql::SQLException& error)
		{
			Logger::GetInstance().error(operation + " query failed, MySQL " +
				std::to_string(error.getErrorCode()));
		}
		catch (const std::exception&)
		{
			Logger::GetInstance().error(operation + " load failed");
		}
		// Never acknowledge an empty inbox when the query actually failed.
		result["code"] = 503;
		result["msg"] = "private history unavailable";
		auto response = HttpResponse::newHttpJsonResponse(result);
		response->setStatusCode(k503ServiceUnavailable);
		return response;
	}

	static std::optional<std::string> getAuthenticatedUser(const HttpRequestPtr& req)
	{
		static JwtTokenUtil tokenUtil(
			"c9bb708f526d420ea88d83cd316d662921646869efaf425eb150ab99d20f48bc");
		auto token = tokenUtil.extractBearerToken(req);
		if (!token || !tokenUtil.verifyToken(*token)) return std::nullopt;
		const auto payload = tokenUtil.parsePayload(*token);
		const auto user = payload.find("userId");
		if (user == payload.end() || user->second.empty()) return std::nullopt;
		return user->second;
	}
};
