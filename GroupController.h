#pragma once
#include "ChatQuery.h"
#include <drogon/HttpController.h>
#include <openssl/md5.h>
#include <string>
#include "Logger.h"
#include "JwtTokenUtil.h"
#include "GroupService.h"
#include "FlashService.h"
#include "ChatManageController.h"
using namespace drogon;
using namespace drogon::orm;

class GroupController : public HttpController<GroupController> {
public:
	METHOD_LIST_BEGIN
		ADD_METHOD_TO(GroupController::getAllGroup, "/api/group/getGroups", Post);
		ADD_METHOD_TO(GroupController::getGroupMembers, "/api/group/getGroupMember", Post);
		ADD_METHOD_TO(GroupController::getGroupChatRecord, "/api/group/groupChatRecord", Post);
		ADD_METHOD_TO(GroupController::createGroup, "/api/group/createGroup", Post);
		ADD_METHOD_TO(GroupController::addGroupMember, "/api/group/addGroup", Post);
		ADD_METHOD_TO(GroupController::minueGroupMember, "/api/group/minuGroup", Post);
		ADD_METHOD_TO(GroupController::updateGroupMemberInfo, "/api/group/updateGroupMemberInfo", Post);
		ADD_METHOD_TO(GroupController::updateGroupInfo, "/api/group/updateGroupInfo", Post);
		ADD_METHOD_TO(GroupController::getGroupConversations, "/api/group/groupConversation", Post);
		ADD_METHOD_TO(GroupController::deleteGroupChatHistory, "/api/group/deleteGroupChatHistory", Post);
	
	
	METHOD_LIST_END
	// 获取用户所有群组信息
		void getAllGroup(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isMember("userName")) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		GroupService groupService;
		callback(HttpResponse::newHttpJsonResponse(groupService.getAllGroups(*json)));
		

	}
	//获取群的所有成员信息
	void getGroupMembers(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("groupId")) {
			response_data["code"] = 99;
			response_data["msg"] = "invalid request body";
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}

		try {
			GroupService groupService;
			callback(HttpResponse::newHttpJsonResponse(groupService.getGroupMembers(*json)));
		}
		catch (const std::exception& e) {
			Logger::GetInstance().error(std::string("getGroupMembers failed: ") + e.what());
			response_data["code"] = 98;
			response_data["msg"] = "internal server error";
			callback(HttpResponse::newHttpJsonResponse(response_data));
		}
		catch (...) {
			Logger::GetInstance().error("getGroupMembers failed: unknown exception");
			response_data["code"] = 98;
			response_data["msg"] = "internal server error";
			callback(HttpResponse::newHttpJsonResponse(response_data));
		}
	}
	//获取群的聊天记录
	void getGroupChatRecord(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("groupId")) {
			response_data["code"] = 99;
			response_data["msg"] = "invalid request body";
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}

		try {
			const auto user = getAuthenticatedUser(req);
			if (!user) {
				response_data["code"] = 401;
				response_data["msg"] = "unauthorized";
				auto response = HttpResponse::newHttpJsonResponse(response_data);
				response->setStatusCode(k401Unauthorized);
				callback(response);
				return;
			}
			single_node::query(req, callback, [json, user] {
                return HttpResponse::newHttpJsonResponse(GroupService().getGroupChatRecord(*json, *user));
            });
		}
		catch (const std::exception& e) {
			Logger::GetInstance().error(std::string("getGroupChatRecord failed: ") + e.what());
			response_data["code"] = 98;
			response_data["msg"] = "internal server error";
			callback(HttpResponse::newHttpJsonResponse(response_data));
		}
		catch (...) {
			Logger::GetInstance().error("getGroupChatRecord failed: unknown exception");
			response_data["code"] = 98;
			response_data["msg"] = "internal server error";
			callback(HttpResponse::newHttpJsonResponse(response_data));
		}
	}
	// 群主或管理员删除全群聊天记录
	void deleteGroupChatHistory(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("groupId") || !json->isMember("userName"))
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

		GroupService groupService;
		const auto memberIds = groupService.getUserIds((*json)["groupId"].asInt());
		const Json::Value result = groupService.deleteGroupChatHistory(*json);
		if (result["code"].asInt() == 100)
		{
			ChatWSServer::notifyGroupHistoryDeleted(
				memberIds,
				(*json)["groupId"].asUInt64(),
				(*json)["userName"].asString());
		}
		callback(HttpResponse::newHttpJsonResponse(result));
	}
	//获取群的会话列表
	void getGroupConversations(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isMember("userName")) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
        single_node::query(req, callback, [json] {
            return HttpResponse::newHttpJsonResponse(GroupService().getGroupConversations(*json));
        });
	}
	//创建群聊
	void createGroup(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();

		Json::Value response_data;
        if (json && (*json)["temporary"].isBool() && (*json)["temporary"].asBool()) {
            try {
                const auto actor = getAuthenticatedUser(req);
                if (!actor || actor->empty()) throw 401;
                auto input = *json;
                input["op"] = "create";
                response_data = flash::Service::handle(input, *actor);
            } catch (int status) { response_data["code"] = status; }
            catch (...) { response_data["code"] = 503; }
            callback(HttpResponse::newHttpJsonResponse(response_data));
            return;
        }
        // Reserved server-issued IDs cannot be claimed via ordinary creation.
        if (json && (!(*json)["groupId"].isInt() || (*json)["groupId"].asInt() >= 10000000)) {
            response_data["code"] = 99;
            callback(HttpResponse::newHttpJsonResponse(response_data));
            return;
        }
		if (!json || !json->isMember("createUserName") || !json->isMember("groupId") || !json->isMember("groupName")) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		GroupService groupService;
		callback(HttpResponse::newHttpJsonResponse(groupService.createGroup(*json)));
	}
	//群添加用户
	void addGroupMember(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("groupId") ||
			!json->isMember("userNames"))
		{
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		const auto authenticatedUser = getAuthenticatedUser(req);
		if (!authenticatedUser)
		{
			response_data["code"] = 401;
			response_data["msg"] = "unauthorized";
			auto response = HttpResponse::newHttpJsonResponse(response_data);
			response->setStatusCode(k401Unauthorized);
			callback(response);
			return;
		}
		Json::Value request = *json;
		request["operatorId"] = *authenticatedUser;

		GroupService groupService;
		response_data = groupService.addGroupMember(request);
		if (response_data["code"].asInt() == 100 &&
			response_data["systemMessages"].isArray())
		{
			ChatWSServer::notifyGroupSystemMessages(
				groupService.getUserIds(request["groupId"].asInt()),
				response_data["systemMessages"]);
		}
		callback(HttpResponse::newHttpJsonResponse(response_data));
	}
	//移除用户出群
	void minueGroupMember(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("userNames") || !json->isMember("groupId"))
		{
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		const auto authenticatedUser = getAuthenticatedUser(req);
		if (!authenticatedUser)
		{
			response_data["code"] = 401;
			response_data["msg"] = "unauthorized";
			auto response = HttpResponse::newHttpJsonResponse(response_data);
			response->setStatusCode(k401Unauthorized);
			callback(response);
			return;
		}
		Json::Value request = *json;
		request["operatorId"] = *authenticatedUser;

		GroupService groupService;
		const Json::Value result = groupService.minuGroupMember(request);
		if (result["code"].asInt() == 100 && result["removedUsers"].isArray())
		{
			std::vector<std::string> removedUsers;
			for (const auto& user : result["removedUsers"])
			{
				if (user.isString()) removedUsers.push_back(user.asString());
			}
			ChatWSServer::notifyGroupMembersRemoved(
				removedUsers, request["groupId"].asUInt64(), *authenticatedUser);
		}
		callback(HttpResponse::newHttpJsonResponse(result));
	}
	//更新成员群信息
	void updateGroupMemberInfo(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();
		Json::Value response_data;
		if (!json || !json->isMember("groupId") ||
			!json->isMember("userName")) 
		{
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		const auto authenticatedUser = getAuthenticatedUser(req);
		if (!authenticatedUser)
		{
			response_data["code"] = 401;
			response_data["msg"] = "unauthorized";
			auto response = HttpResponse::newHttpJsonResponse(response_data);
			response->setStatusCode(k401Unauthorized);
			callback(response);
			return;
		}
		Json::Value request = *json;
		request["operatorId"] = *authenticatedUser;

		GroupService groupService;
		const Json::Value result = groupService.updateGroupMemberInfo(request);
		if (result["code"].asInt() == 100)
		{
			const auto members = groupService.getUserIds(request["groupId"].asInt());
			if (request.isMember("role"))
			{
				ChatWSServer::notifyGroupMemberRoleUpdated(
					members,
					request["groupId"].asUInt64(),
					request["userName"].asString(),
					static_cast<uint8_t>(request["role"].asUInt()),
					*authenticatedUser);
			}
			if (request.isMember("muted"))
			{
				ChatWSServer::notifyGroupMemberMuteUpdated(
					members,
					request["groupId"].asUInt64(),
					request["userName"].asString(),
					request["muted"].asBool(),
					*authenticatedUser);
			}
			if (result["systemMessages"].isArray())
			{
				ChatWSServer::notifyGroupSystemMessages(
					members, result["systemMessages"]);
			}
		}
		callback(HttpResponse::newHttpJsonResponse(result));
	}
	//更新群信息
	void updateGroupInfo(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isMember("groupId"))
		{
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		GroupService groupService;
		callback(HttpResponse::newHttpJsonResponse(groupService.updateGroupInfo(*json)));
	}

private:
	static std::optional<std::string> getAuthenticatedUser(const HttpRequestPtr& req)
	{
	    const auto actor = req->attributes()->get<std::string>("verified-actor");
	    if (actor.empty()) return std::nullopt;
	    return actor;
	}
};
