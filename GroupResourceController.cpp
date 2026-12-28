#include "MediaStorage.h"
#include "GroupResourceController.h"
#include "FilesController.h"
#include "ImageThumbnail.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <sstream>
#include <fstream>

#include <drogon/MultiPart.h>
#include <json/json.h>

#include "GroupMemberDao.h"
#include "GroupResourceDao.h"
#include "Logger.h"

namespace
{
constexpr std::size_t kMaxPhotoBytes = 5ULL * 1024 * 1024;
constexpr std::size_t kMaxCoverBytes = 2ULL * 1024 * 1024;
constexpr std::size_t kMaxAlbumVideoBytes = 300ULL * 1024 * 1024;
constexpr std::size_t kMaxFileBytes = 300ULL * 1024 * 1024;
const std::filesystem::path kResourceRoot = "groupResourceData";
std::atomic<std::uint64_t> sequence{0};

drogon::HttpResponsePtr reply(int code, const std::string& message,
                              drogon::HttpStatusCode status = drogon::k200OK)
{
    Json::Value value;
    value["code"] = code;
    value["message"] = message;
    auto response = drogon::HttpResponse::newHttpJsonResponse(value);
    response->setStatusCode(status);
    return response;
}

std::uint64_t uintValue(const std::string& value)
{
    try { return value.empty() ? 0 : std::stoull(value); }
    catch (...) { return 0; }
}

bool safeOriginalName(const std::string& value)
{
    if (value.empty() || value.size() > 255) return false;
    return std::none_of(value.begin(), value.end(), [](unsigned char ch) {
        return ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\';
    });
}

std::string lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::string photoMime(std::string_view data)
{
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xff &&
        static_cast<unsigned char>(data[1]) == 0xd8 &&
        static_cast<unsigned char>(data[2]) == 0xff) return "image/jpeg";
    static constexpr unsigned char png[] = {0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a};
    if (data.size() >= sizeof(png) && std::equal(std::begin(png), std::end(png),
        reinterpret_cast<const unsigned char*>(data.data()))) return "image/png";
    if (data.size() >= 12 && data.substr(0,4) == "RIFF" && data.substr(8,4) == "WEBP") return "image/webp";
    return {};
}

std::string mimeFor(const std::string& name, std::string_view data)
{
    const auto image = photoMime(data);
    if (!image.empty()) return image;
    const auto dot = name.find_last_of('.');
    const auto ext = dot == std::string::npos ? std::string{} : lower(name.substr(dot));
    if ((ext == ".mp4" || ext == ".m4v") && data.size() >= 12 && data.substr(4,4) == "ftyp") return "video/mp4";
    if (ext == ".mov" && data.size() >= 12 && data.substr(4,4) == "ftyp") return "video/quicktime";
    if (ext == ".pdf") return "application/pdf";
    if (ext == ".txt") return "text/plain";
    if (ext == ".zip") return "application/zip";
    return "application/octet-stream";
}

bool isAlbumMime(const std::string& mime)
{
    return mime.rfind("image/", 0) == 0 || mime == "video/mp4" ||
        mime == "video/quicktime";
}

Json::Value toJson(const GroupResourceModel& item, const std::string& viewer,
                   bool manager)
{
    Json::Value value;
    value["resourceId"] = Json::UInt64(item.getResourceId());
    value["groupId"] = Json::UInt64(item.getGroupId());
    value["resourceType"] = item.getResourceType();
    value["originalName"] = item.getOriginalName();
    value["mimeType"] = item.getMimeType();
    value["fileSize"] = Json::UInt64(item.getFileSize());
    value["uploaderId"] = item.getUploaderId();
    value["createdAt"] = Json::UInt64(item.getCreatedAt());
    value["hasCover"] = !item.getCoverStoredName().empty();
    value["canDelete"] = manager || viewer == item.getUploaderId();
    return value;
}
}

void GroupResourceController::upload(const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    const auto groupId = uintValue(req->getParameter("groupId"));
    const auto userName = req->getParameter("userName");
    const auto type = static_cast<std::uint8_t>(uintValue(req->getParameter("resourceType")));
    if (!groupId || userName.empty() || (type != 1 && type != 2) ||
        !GroupMemberDao().isUserInGroup(groupId, userName))
    {
        callback(reply(403, "Not an active group member", drogon::k403Forbidden)); return;
    }
    drogon::MultiPartParser parser;
    if (parser.parse(req) != 0 || parser.getFiles().empty() ||
        parser.getFiles().size() > 2)
    {
        callback(reply(400, "One media file and an optional JPEG cover are required",
            drogon::k400BadRequest)); return;
    }
    const auto& files = parser.getFiles();
    std::size_t mediaIndex = 0;
    std::size_t coverIndex = files.size();
    if (files.size() == 2)
    {
        const auto firstMime = mimeFor(files[0].getFileName(), files[0].fileContent());
        const auto secondMime = mimeFor(files[1].getFileName(), files[1].fileContent());
        if (firstMime.rfind("video/", 0) == 0 && secondMime == "image/jpeg")
        {
            mediaIndex = 0; coverIndex = 1;
        }
        else if (secondMime.rfind("video/", 0) == 0 && firstMime == "image/jpeg")
        {
            mediaIndex = 1; coverIndex = 0;
        }
        else
        {
            callback(reply(415, "A cover is only accepted as JPEG with a video",
                drogon::k415UnsupportedMediaType)); return;
        }
        if (files[coverIndex].fileLength() == 0 ||
            files[coverIndex].fileLength() > kMaxCoverBytes)
        {
            callback(reply(413, "Video cover exceeds 2MB",
                drogon::k413RequestEntityTooLarge)); return;
        }
    }
    const auto& file = files[mediaIndex];
    const auto originalName = file.getFileName();
    const auto size = file.fileLength();
    if (!safeOriginalName(originalName) || size == 0)
    {
        callback(reply(400, "Invalid file", drogon::k400BadRequest)); return;
    }
    const auto mime = mimeFor(originalName, file.fileContent());
    if (type == 2 && !isAlbumMime(mime))
    {
        callback(reply(415, "Album only accepts JPEG, PNG, WebP, MP4, M4V or MOV", drogon::k415UnsupportedMediaType)); return;
    }
    const auto limit = type == 1 ? kMaxFileBytes :
        (mime.rfind("video/", 0) == 0 ? kMaxAlbumVideoBytes : kMaxPhotoBytes);
    if (size > limit)
    {
        callback(reply(413, mime.rfind("video/", 0) == 0 ?
            "Video exceeds 300MB" : "Photo exceeds 5MB",
            drogon::k413RequestEntityTooLarge)); return;
    }
    auto extension = lower(std::filesystem::path(originalName).extension().string());
    if (extension.size() > 12 || !std::all_of(extension.begin() + (extension.empty() ? 0 : 1), extension.end(), [](unsigned char ch) { return std::isalnum(ch) != 0; })) extension.clear();
    const auto now = Logger::GetInstance().getcurrentTime();
    const auto storedName = std::to_string(now) + "_" + std::to_string(sequence.fetch_add(1)) + extension;
    const auto coverStoredName = coverIndex < files.size() ?
        std::to_string(now) + "_" + std::to_string(sequence.fetch_add(1)) + ".cover.jpg" :
        std::string();
    const auto directory = kResourceRoot / std::to_string(groupId);
    std::vector<media::Part> parts{{directory / storedName,file.fileContent()}};
    if (!coverStoredName.empty())
        parts.push_back({directory / coverStoredName,files[coverIndex].fileContent()});
    const auto saved = media::storage().save(parts);
    if (saved.outcome == media::Outcome::full) {
        callback(reply(507, media::fullMessage, drogon::k507InsufficientStorage)); return;
    }
    if (saved.outcome != media::Outcome::saved) {
        callback(reply(500, "Upload failed", drogon::k500InternalServerError)); return;
    }
    const auto& target = saved.files.front();
    bool inserted = false;
    try
    {
        GroupResourceModel resource;
        resource.setGroupId(groupId); resource.setResourceType(type);
        resource.setOriginalName(originalName); resource.setStoredName(storedName);
        resource.setCoverStoredName(coverStoredName);
        resource.setMimeType(mime); resource.setFileSize(size);
        resource.setUploaderId(userName); resource.setCreatedAt(now);
        if (!GroupResourceDao().insert(resource)) throw std::runtime_error("database insert failed");
        inserted = true;
        Json::Value value; value["code"] = 100; value["data"] = toJson(resource, userName, false);
        if (type == 2 && mime.rfind("image/", 0) == 0) api::warmPreview(target, 320);
        callback(drogon::HttpResponse::newHttpJsonResponse(value));
    }
    catch (const std::exception& error)
    {
        std::error_code ignored;
        if (!inserted) for (const auto& path : saved.files)
            std::filesystem::remove(path, ignored);
        Logger::GetInstance().error(std::string("group resource upload failed: ") + error.what());
        callback(reply(500, "Upload failed", drogon::k500InternalServerError));
    }
}

void GroupResourceController::list(const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    const auto groupId = uintValue(req->getParameter("groupId"));
    const auto userName = req->getParameter("userName");
    const auto type = static_cast<std::uint8_t>(uintValue(req->getParameter("resourceType")));
    const auto role = GroupMemberDao().getActiveMemberRole(groupId, userName);
    if (!role || (type != 1 && type != 2)) { callback(reply(403, "Not an active group member", drogon::k403Forbidden)); return; }
    try
    {
        Json::Value items(Json::arrayValue);
        for (const auto& item : GroupResourceDao().list(groupId, type)) items.append(toJson(item, userName, *role >= 1));
        Json::Value value; value["code"] = 100; value["items"] = std::move(items);
        callback(drogon::HttpResponse::newHttpJsonResponse(value));
    }
    catch (...) { callback(reply(500, "List failed", drogon::k500InternalServerError)); }
}

void GroupResourceController::download(const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    const auto resourceId = uintValue(req->getParameter("resourceId"));
    const auto userName = req->getParameter("userName");
    try
    {
        const auto resource = GroupResourceDao().get(resourceId);
        if (!resource || !GroupMemberDao().isUserInGroup(resource->getGroupId(), userName)) { callback(reply(404, "Resource not found", drogon::k404NotFound)); return; }
        const auto path = media::storage().find(kResourceRoot / std::to_string(resource->getGroupId()) / resource->getStoredName());
        if (path.empty() || !std::filesystem::is_regular_file(path)) { callback(reply(404, "Resource file not found", drogon::k404NotFound)); return; }
        if (req->getParameter("thumb") == "1" && resource->getMimeType().rfind("image/", 0) == 0)
        {
            api::serveImage(req, path, resource->getMimeType(), std::move(callback));
            return;
        }
        auto response = api::rangedMedia(req,path,resource->getMimeType());

        if (resource->getResourceType() == 1 && resource->getMimeType().rfind("video/", 0) != 0) response->addHeader("Content-Disposition", "attachment; filename=resource");
        callback(response);
    }
    catch (...) { callback(reply(500, "Download failed", drogon::k500InternalServerError)); }
}

void GroupResourceController::cover(const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    const auto resourceId = uintValue(req->getParameter("resourceId"));
    const auto userName = req->getParameter("userName");
    try
    {
        const auto resource = GroupResourceDao().get(resourceId);
        if (!resource || resource->getCoverStoredName().empty() ||
            !GroupMemberDao().isUserInGroup(resource->getGroupId(), userName))
        {
            callback(reply(404, "Cover not found", drogon::k404NotFound)); return;
        }
        const auto path = media::storage().find(kResourceRoot / std::to_string(resource->getGroupId()) / resource->getCoverStoredName());
        if (path.empty() || !std::filesystem::is_regular_file(path))
        {
            callback(reply(404, "Cover file not found", drogon::k404NotFound)); return;
        }
        auto response = drogon::HttpResponse::newFileResponse(
            path.string(), "", drogon::CT_CUSTOM, "image/jpeg", req);
        response->addHeader("Cache-Control", "private, max-age=31536000, immutable");
        response->addHeader("X-Content-Type-Options", "nosniff");
        callback(response);
    }
    catch (...) { callback(reply(500, "Cover download failed", drogon::k500InternalServerError)); }
}

void GroupResourceController::uploadCover(const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    const auto resourceId = uintValue(req->getParameter("resourceId"));
    const auto userName = req->getParameter("userName");
    try
    {
        auto resource = GroupResourceDao().get(resourceId);
        if (!resource || resource->getMimeType().rfind("video/", 0) != 0)
        {
            callback(reply(404, "Video resource not found", drogon::k404NotFound)); return;
        }
        const auto role = GroupMemberDao().getActiveMemberRole(
            resource->getGroupId(), userName);
        if (!role || (userName != resource->getUploaderId() && *role < 1))
        {
            callback(reply(403, "No permission to upload cover",
                drogon::k403Forbidden)); return;
        }

        drogon::MultiPartParser parser;
        if (parser.parse(req) != 0 || parser.getFiles().size() != 1)
        {
            callback(reply(400, "Exactly one JPEG cover is required",
                drogon::k400BadRequest)); return;
        }
        const auto& cover = parser.getFiles().front();
        if (cover.fileLength() == 0 || cover.fileLength() > kMaxCoverBytes)
        {
            callback(reply(413, "Video cover exceeds 2MB",
                drogon::k413RequestEntityTooLarge)); return;
        }
        if (photoMime(cover.fileContent()) != "image/jpeg")
        {
            callback(reply(415, "Video cover must be JPEG",
                drogon::k415UnsupportedMediaType)); return;
        }

        const auto now = Logger::GetInstance().getcurrentTime();
        const auto storedName = std::to_string(now) + "_" +
            std::to_string(sequence.fetch_add(1)) + ".cover.jpg";
        const auto directory = kResourceRoot /
            std::to_string(resource->getGroupId());
        const auto saved = media::storage().save({{directory / storedName,cover.fileContent()}});
        if (saved.outcome == media::Outcome::full) {
            callback(reply(507, media::fullMessage, drogon::k507InsufficientStorage)); return;
        }
        if (saved.outcome != media::Outcome::saved) throw std::runtime_error("cover save failed");
        try {
            if (!GroupResourceDao().updateCover(resourceId, storedName))
                throw std::runtime_error("cover database update failed");
        } catch (...) {
            std::error_code ignored;
            std::filesystem::remove(saved.files.front(), ignored);
            throw;
        }
        const auto previousCover = resource->getCoverStoredName();
        resource->setCoverStoredName(storedName);
        if (!previousCover.empty() && previousCover != storedName)
        {
            std::error_code ignored;
            std::filesystem::remove(media::storage().find(directory / previousCover), ignored);
        }
        Json::Value value;
        value["code"] = 100;
        value["data"] = toJson(*resource, userName, *role >= 1);
        callback(drogon::HttpResponse::newHttpJsonResponse(value));
    }
    catch (const std::exception& error)
    {
        Logger::GetInstance().error(
            std::string("group resource cover upload failed: ") + error.what());
        callback(reply(500, "Cover upload failed",
            drogon::k500InternalServerError));
    }
}

void GroupResourceController::remove(const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback)
{
    const auto json = req->getJsonObject();
    if (!json) { callback(reply(400, "Invalid JSON", drogon::k400BadRequest)); return; }
    const auto resourceId = (*json)["resourceId"].asUInt64();
    const auto operatorId = (*json)["userName"].asString();
    try
    {
        const auto resource = GroupResourceDao().get(resourceId);
        if (!resource) { callback(reply(404, "Resource not found", drogon::k404NotFound)); return; }
        const auto role = GroupMemberDao().getActiveMemberRole(resource->getGroupId(), operatorId);
        if (!role || (operatorId != resource->getUploaderId() && *role < 1)) { callback(reply(403, "No permission to delete", drogon::k403Forbidden)); return; }
        if (!GroupResourceDao().markDeleted(resourceId, operatorId, Logger::GetInstance().getcurrentTime())) { callback(reply(409, "Already deleted", drogon::k409Conflict)); return; }
        std::error_code ignored;
        const auto source = media::storage().find(kResourceRoot / std::to_string(resource->getGroupId()) / resource->getStoredName());
        if (!source.empty() && std::filesystem::remove(source, ignored)) media::discardDigest(source);
        if (!source.empty() && resource->getMimeType().rfind("image/", 0) == 0) api::thumbnail::erase(source);
        if (!resource->getCoverStoredName().empty())
            std::filesystem::remove(media::storage().find(kResourceRoot / std::to_string(resource->getGroupId()) / resource->getCoverStoredName()), ignored);
        callback(reply(100, "success"));
    }
    catch (...) { callback(reply(500, "Delete failed", drogon::k500InternalServerError)); }
}

// The existing unique (groupId,storedName) index is the commit key.
Json::Value GroupResourceController::commitTransfer(std::uint64_t groupId, int type,
    const std::string& actor,const std::string& name,const std::filesystem::path& path)
{
    if (!safeOriginalName(name) || (type!=1 && type!=2)) throw 400;
    if (!GroupMemberDao().isUserInGroup(groupId,actor)) throw 403;
    const auto stored=path.filename().string();
    auto existing=GroupResourceDao().byStoredName(groupId,stored);
    if (existing) {
        if (existing->getUploaderId()!=actor || existing->getOriginalName()!=name ||
            existing->getResourceType()!=type) throw 409;
        return toJson(*existing,actor,false);
    }
    char header[16]{};
    std::ifstream stream(path,std::ios::binary);
    stream.read(header,sizeof(header));
    if (stream.bad() || stream.gcount()==0) throw 503;
    auto mime=mimeFor(name,{header,static_cast<std::size_t>(stream.gcount())});
    // Large image attachments must not enter the album's in-memory decode path.
    if (type==1 && mime.rfind("image/",0)==0) mime="application/octet-stream";
    if (type==2 && mime.rfind("video/",0)!=0) throw 415;
    GroupResourceModel resource;
    resource.setGroupId(groupId);
    resource.setResourceType(static_cast<std::uint8_t>(type));
    resource.setOriginalName(name);
    resource.setStoredName(stored);
    resource.setCoverStoredName("");
    resource.setMimeType(mime);
    resource.setFileSize(std::filesystem::file_size(path));
    resource.setUploaderId(actor);
    resource.setCreatedAt(Logger::GetInstance().getcurrentTime());
    if (!GroupResourceDao().insert(resource)) throw 500;
    return toJson(resource,actor,false);
}
