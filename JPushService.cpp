#include "JPushService.h"

#include <drogon/drogon.h>
#include <drogon/utils/Utilities.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <map>
#include <tuple>
#include <unordered_set>
#include "Logger.h"
#include "PushDeviceRegistrationDao.h"

namespace
{
struct JPushConfig
{
    std::string appKey;
    std::string masterSecret;
    bool valid() const { return !appKey.empty() && !masterSecret.empty(); }
};

JPushConfig loadConfig()
{
    static std::mutex mutex;
    static JPushConfig cached;
    static bool loaded = false;
    std::lock_guard<std::mutex> lock(mutex);
    if (loaded) return cached;
    loaded = true;
    const std::filesystem::path path =
        std::filesystem::current_path() / "config" / "jpush.local.json";
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        Logger::GetInstance().error(
            "JPush config missing: " + path.string());
        return cached;
    }
    Json::Value root;
    Json::CharReaderBuilder builder;
    std::string errors;
    if (!Json::parseFromStream(builder, input, &root, &errors))
    {
        Logger::GetInstance().error("JPush config invalid JSON");
        return cached;
    }
    cached.appKey = root["appKey"].asString();
    cached.masterSecret = root["masterSecret"].asString();
    if (!cached.valid())
        Logger::GetInstance().error("JPush config has empty credentials");
    else
        Logger::GetInstance().info("JPush config loaded successfully");
    return cached;
}

// Android must launch the activity directly; a receiver cannot reliably
// bring the app to the foreground. Never interpolate message text or names.
void setChatIntent(Json::Value& android, const Json::Value& extras,
                   const std::vector<std::string>& recipients)
{
    if (!extras.isObject()) return;
    const auto& type = extras["eventType"];
    if (type != "privateMessage" && type != "groupMessage") return;
    const bool group = type == "groupMessage";
    const auto& id = extras[group ? "groupId" : "senderId"];
    if (!id.isString() && !id.isIntegral()) return;
    const std::string value = id.asString();
    if (value.empty() || value.size() > 128 ||
        value.find_first_not_of(group ? "0123456789" :
            "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-.") != std::string::npos) return;

    std::string url = "intent:#Intent;action=com.yxcod.bigchat.OPEN_CHAT;"
        "component=com.yxcod.bigchat/com.example.flutter_base.MainActivity;";
    if (!group)
    {
        if (recipients.size() != 1 || recipients.front().empty() ||
            recipients.front().size() > 128 ||
            recipients.front().find_first_not_of(
                "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-.") != std::string::npos) return;
        url += "S.bcOwner=" + recipients.front() + ";";
    }
    url += group ? "S.bcGroup=" : "S.bcPeer=";
    url += value + ";end";
    android["intent"]["url"] = url;
}

// A batch must share the same platform, APNs environment and preferences.
std::vector<Json::Value> notificationBatches(
    const std::vector<PushDeviceRegistrationModel>& devices,
    const std::vector<std::string>& users, const std::string& title,
    const std::string& body, const Json::Value& extras,
    bool allowSound, bool allowVibration)
{
    using Preferences = std::tuple<std::string, bool, bool>;
    std::map<Preferences, std::vector<std::string>> batches;
    std::unordered_set<std::string> seen;
    for (const auto& device : devices)
    {
        const auto& os = device.getPlatform();
        if (os != "android" && os != "ios" && os != "ios_dev") continue;
        const auto& id = device.getRegistrationId();
        if (!device.isBannerEnabled() || id.empty() || !seen.insert(id).second) continue;
        batches[{os, allowSound && device.isSoundEnabled(),
                 os == "android" && allowVibration && device.isVibrationEnabled()}].push_back(id);
    }
    std::vector<Json::Value> result;
    for (const auto& batch : batches)
    {
        const auto& [os, sound, vibrate] = batch.first;
        const bool apple = os != "android";
        Json::Value payload;
        payload["platform"].append(apple ? "ios" : "android");
        auto& message = payload["notification"][apple ? "ios" : "android"];
        if (extras.isObject()) message["extras"] = extras;
        if (apple)
        {
            message["alert"]["title"] = title;
            message["alert"]["body"] = body;
            message["sound"] = sound ? "default" : "";
            payload["options"]["apns_production"] = os == "ios";
        }
        else
        {
            message["alert"] = body;
            message["title"] = title;
            message["builder_id"] = 1;
            message["priority"] = 1;
            message["alert_type"] = (sound ? 1 : 0) + (vibrate ? 2 : 0);
            setChatIntent(message, extras, users);
        }
        auto& ids = payload["audience"]["registration_id"];
        for (const auto& id : batch.second)
        {
            ids.append(id);
            if (ids.size() == 1000)
            {
                result.push_back(payload);
                ids.clear();
            }
        }
        if (!ids.empty()) result.push_back(payload);
    }
    return result;
}

std::string compactJson(const Json::Value& value)
{
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, value);
}
}

void JPushService::pushToUsers(const std::vector<std::string>& userNames,
                               const std::string& title,
                               const std::string& body,
                               const Json::Value& extras,
                               bool allowSound,
                               bool allowVibration)
{
    if (userNames.empty() || body.empty()) return;
    const auto config = loadConfig();
    if (!config.valid()) return;
    std::vector<PushDeviceRegistrationModel> devices;
    try
    {
        devices = PushDeviceRegistrationDao().getBackgroundDevices(userNames);
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("JPush device lookup failed: ") + error.what());
        return;
    }
    if (devices.empty()) return;

    for (const auto& payload : notificationBatches(
             devices, userNames, title, body, extras, allowSound, allowVibration))
    {
        auto request = drogon::HttpRequest::newHttpJsonRequest(payload);
        request->setMethod(drogon::Post);
        request->setPath("/v3/push");
        request->addHeader(
            "Authorization",
            "Basic " + drogon::utils::base64Encode(
                config.appKey + ":" + config.masterSecret));
        auto client = drogon::HttpClient::newHttpClient("https://api.jpush.cn");
        client->sendRequest(request,
            [client](drogon::ReqResult result,
                     const drogon::HttpResponsePtr& response) {
                if (result != drogon::ReqResult::Ok || !response ||
                    response->statusCode() < 200 || response->statusCode() >= 300)
                {
                    const int status = response
                        ? static_cast<int>(response->statusCode()) : 0;
                    Logger::GetInstance().error(
                        "JPush request failed, httpStatus=" +
                        std::to_string(status));
                }
            },
            10.0);
    }
}
