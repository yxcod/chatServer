#pragma once
#include <drogon/HttpController.h>
#include <openssl/md5.h>
#include <string>
#include "UserInfoService.h"
#include "DriveService.h"
#include "UserLoginService.h"
#include "AdminService.h"
#include "PasswordRecovery.h"
#include "AccountDeletionService.h"
#include "JwtTokenUtil.h"
using namespace drogon;
using namespace drogon::orm;

class UserController : public HttpController<UserController> {
public:
	METHOD_LIST_BEGIN
	ADD_METHOD_TO(UserController::registerUser, "/api/user/register", Post);
	ADD_METHOD_TO(UserController::login, "/api/user/login", Post);
	ADD_METHOD_TO(UserController::getUserInfo, "/api/user/userInfo", Post);
	ADD_METHOD_TO(UserController::userPasswordChange, "/api/user/passwordModify", Post);
	ADD_METHOD_TO(UserController::userPasswordReset, "/api/user/passwordReset", Post);
    ADD_METHOD_TO(UserController::userPasswordReset, "/api/user/recoverPassword", Post);
    ADD_METHOD_TO(UserController::userPasswordReset, "/api/user/requestRecoveryCode", Post);
	ADD_METHOD_TO(UserController::userInfoChange, "/api/user/userInfoModify", Post);
	ADD_METHOD_TO(UserController::deleteAccount, "/api/user/deleteAccount", Post);
	METHOD_LIST_END

	void deleteAccount(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		Json::Value result;
		const auto json = req->getJsonObject();
		const auto actor = req->attributes()->get<std::string>("verified-actor");
		if (actor.empty() || !json || !json->isObject() || !(*json)["password"].isString())
		{
			result["code"] = 401;
			result["message"] = u8"登录状态已失效";
			callback(HttpResponse::newHttpJsonResponse(result));
			return;
		}
		callback(HttpResponse::newHttpJsonResponse(
			AccountDeletionService().deleteAccount(
				actor, (*json)["password"].asString())));
	}
	// 用户注册
	void registerUser(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) 
	{
		std::cout << "registerUser\n";
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isObject() || !(*json)["userName"].isString() || !json->isMember("password")) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		std::string userAccount = (*json)["userName"].asString();
		std::string password = (*json)["password"].asString();
		UserLoginService login;
		callback(HttpResponse::newHttpJsonResponse(login.registerUser(userAccount, password)));
	
		
	}

	// 用户登陆
	void login(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) {
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isObject() || !(*json)["userName"].isString() || !json->isMember("password")) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		std::string userAccount = (*json)["userName"].asString();
		std::string password = (*json)["password"].asString();
		UserLoginService login;
        if(json->isMember("vaultPair")){
            Json::Value answer;
            try{
                if((*json)["vaultPair"]!=true||req->body().size()>4096)throw 400;
                answer=drive::Service::pair(*json,userAccount);
            }catch(...){answer["code"]=403;}
            callback(HttpResponse::newHttpJsonResponse(answer));
            return;
        }
		auto result = login.login(userAccount, password, (*json)["game"]=="bug_hunter");
		consoleapp::recordLogin(userAccount, result["code"].asInt(), req->peerAddr().toIp(),
                                req->getHeader("x-forwarded-for"));
        result["safety"] = consoleapp::safetyStatus();
		callback(HttpResponse::newHttpJsonResponse(result));
	}
	//获取用户信息
	void getUserInfo(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) {

		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isObject() || !(*json)["userName"].isString()) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		std::string userAccount = (*json)["userName"].asString();
		
		UserInfoService userInfo;
		const auto actor = req->attributes()->get<std::string>("verified-actor");
        callback(HttpResponse::newHttpJsonResponse(userInfo.getUserAllInfo(userAccount, actor)));
	}
	//用户修改密码
	void userPasswordChange(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) {
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isObject() || !(*json)["userName"].isString() || !json->isMember("oldPassword") || !json->isMember("newPassword")) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		std::string userAccount = (*json)["userName"].asString();
		std::string oldPassword = (*json)["oldPassword"].asString();
		std::string newPassword = (*json)["newPassword"].asString();
		UserLoginService login;
		callback(HttpResponse::newHttpJsonResponse(login.changePassword(userAccount, oldPassword, newPassword)));
	}
    // The legacy route must also require a code. New clients use a distinct route
    // so they cannot silently reset without verification on an outdated server.
    void userPasswordReset(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) {
        Json::Value result;
        result["code"] = 99;
        try {
            const auto json = req->getJsonObject();
            auto field = [&](const char* key) -> std::string {
                return json && json->isObject() && (*json)[key].isString() ? (*json)[key].asString() : "";
            };
            const auto account = field("userName");
            const auto password = field("newPassword");
            const auto code = field("securityCode");
            const bool issue = req->path() == "/api/user/requestRecoveryCode";
            if (!PasswordRecovery::instance().allow(req->peerAddr().toIp())) {
                result["code"] = 106;
            } else if (!account.empty() && account.size() <= 200 &&
                       account.find(char(0)) == std::string::npos) {
                UserLoginService login;
                if (issue)
                    result = login.requestRecoveryCode(account);
                else if (password.size() >= 6 && password.size() <= 1024 &&
                         code.size() == 4 && code.find_first_not_of("0123456789") == std::string::npos)
                    result = login.resetPassword(account, password, code);
            }
        } catch (...) {
            result["code"] = 101;
        }
        callback(HttpResponse::newHttpJsonResponse(result));
    }
	//修改个人信息
	void userInfoChange(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) {
		auto json = req->getJsonObject();

		Json::Value response_data;
		if (!json || !json->isObject() || !(*json)["userName"].isString()) {
			response_data["code"] = 99;
			callback(HttpResponse::newHttpJsonResponse(response_data));
			return;
		}
		UserInfoService userInfo;
		callback(HttpResponse::newHttpJsonResponse(userInfo.modifyUserInfo(*json)));
	}
};
