#pragma once
#include "Logger.h"
#include "UserInfoDao.h"
#include "FriendRelationDao.h"
#include <json/json.h>

class UserInfoService
{
public:
	//获取个人信息包括好友列表信息 Json::Value
	Json::Value getUserAllInfo(const std::string& userId, const std::string& viewer);
	//修改个人信息
	Json::Value modifyUserInfo(const Json::Value& userInfo);

private:
	//获取备注
};

