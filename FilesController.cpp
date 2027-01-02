#include "FilesController.h"
#include "FileService.h"
#include "AccessPolicy.h"
#include "GroupMemberDao.h"
#include "GroupResourceController.h"
#include "LargeTransfer.h"
#include "DriveService.h"
#include "DriveCrypto.h"
#include <atomic>
#include "MediaStorage.h"
#include "ImageThumbnail.h"
#include <trantor/utils/ConcurrentTaskQueue.h>
#include <json/json.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <chrono>

namespace {
	constexpr std::size_t kMaxImageBytes = 5 * 1024 * 1024;
	constexpr std::size_t kMaxMomentPhotoBytes = 50 * 1024 * 1024;

	// Match the moment uploader's owner_moment_timestamp_index.ext convention.
	bool isMomentPhoto(const std::string& owner, const std::string& name) {
		const auto prefix = owner + "_moment_";
		if (name.compare(0, prefix.size(), prefix) != 0) return false;
		const auto split = name.find_first_not_of("0123456789", prefix.size());
		if (split == std::string::npos || split == prefix.size() || name[split] != '_') return false;
		const auto dot = name.find_first_not_of("0123456789", split + 1);
		if (dot == std::string::npos || dot == split + 1) return false;
		const auto ext = name.substr(dot);
		return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".webp";
	}

	bool imageSizeAllowed(std::size_t bytes, bool moment) {
		return bytes > 0 && bytes <= (moment ? kMaxMomentPhotoBytes : kMaxImageBytes);
	}

	constexpr std::size_t kMaxVideoBytes = 300ULL * 1024 * 1024;
	constexpr std::size_t kMaxAudioBytes = 10ULL * 1024 * 1024;
	constexpr std::size_t kMaxChatFileBytes = 300ULL * 1024 * 1024;
	const std::filesystem::path kImageRoot = "imageData";
	const std::filesystem::path kVideoRoot = "videoData";
	const std::filesystem::path kAudioRoot = "audioData";
	const std::filesystem::path kChatFileRoot = "fileData";

	bool isSafePathSegment(const std::string& value) {
		if (value.empty() || value == "." || value == ".." || value.size() > 180) {
			return false;
		}
		return std::none_of(value.begin(), value.end(), [](unsigned char ch) {
			return ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\' || ch == ':';
		});
	}

	std::string lowercase(std::string value) {
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
			return static_cast<char>(std::tolower(ch));
		});
		return value;
	}

	std::string detectImageMime(std::string_view data) {
		if (data.size() >= 3 &&
			static_cast<unsigned char>(data[0]) == 0xff &&
			static_cast<unsigned char>(data[1]) == 0xd8 &&
			static_cast<unsigned char>(data[2]) == 0xff) {
			return "image/jpeg";
		}
		static constexpr unsigned char pngSignature[] = {
			0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a
		};
		if (data.size() >= sizeof(pngSignature) &&
			std::equal(std::begin(pngSignature), std::end(pngSignature),
				reinterpret_cast<const unsigned char*>(data.data()))) {
			return "image/png";
		}
		if (data.size() >= 12 && data.substr(0, 4) == "RIFF" && data.substr(8, 4) == "WEBP") {
			return "image/webp";
		}
		return {};
	}

	std::string detectVideoMime(const std::string& filename, std::string_view data) {
		const auto extension = lowercase(std::filesystem::path(filename).extension().string());
		if (data.size() < 12 || data.substr(4, 4) != "ftyp") return {};
		if (extension == ".mp4" || extension == ".m4v") return "video/mp4";
		if (extension == ".mov") return "video/quicktime";
		return {};
	}

	std::string detectAudioMime(const std::string& filename, std::string_view data) {
		const auto extension = lowercase(std::filesystem::path(filename).extension().string());
		if ((extension == ".m4a" || extension == ".mp4") &&
			data.size() >= 12 && data.substr(4, 4) == "ftyp") {
			return "audio/mp4";
		}
		return {};
	}

	drogon::HttpResponsePtr jsonResponse(int code,
		const std::string& message,
		drogon::HttpStatusCode status) {
		Json::Value json;
		json["code"] = code;
		json["message"] = message;
		auto response = drogon::HttpResponse::newHttpJsonResponse(json);
		response->setStatusCode(status);
		return response;
	}

	trantor::ConcurrentTaskQueue& previewWorker() {
		static trantor::ConcurrentTaskQueue worker(1, "image-preview");
		return worker;
	}

	drogon::HttpResponsePtr imageResponse(const std::filesystem::path& path,
		const std::string& mime, unsigned side, bool privacy, const std::string& validator,
		const std::string& range, const std::string& ifRange) {
		using namespace drogon;
		const auto version = api::thumbnail::version(path);
		privacy = privacy || api::thumbnail::isPrivate(version, path);
		const auto etag = api::thumbnail::validator(version, side);
		HttpResponsePtr response;
		if (!privacy && validator == etag) {
			response = HttpResponse::newHttpResponse();
			response->setStatusCode(k304NotModified);
		} else {
			auto bytes = side ? api::thumbnail::jpeg(path, version, privacy, side) : std::string{};
			// The source may expire or be replaced while the worker is decoding.
			if (side && api::thumbnail::version(path) != version)
				return jsonResponse(404, "Image changed", k404NotFound);
			std::optional<api::thumbnail::ByteRange> part;
			if (!range.empty() && !privacy) {
				const auto total = bytes.empty()
					? static_cast<size_t>(std::filesystem::file_size(path)) : bytes.size();
				part = api::thumbnail::rangeFor(total, range, ifRange, etag, privacy);
			}
			if (!bytes.empty()) {
				if (part) {
					bytes.erase(0, part->offset);
					bytes.resize(part->length);
				}
				response = HttpResponse::newHttpResponse();
				response->addHeader("X-Image-Preview", std::to_string(side));
				response->setContentTypeString("image/jpeg");
				response->setBody(std::move(bytes));
			} else {
				response = part
					? HttpResponse::newFileResponse(path.string(), part->offset, part->length, false)
					: HttpResponse::newFileResponse(path.string());
				if (response->statusCode() >= k400BadRequest) return response;
				if (part && api::thumbnail::version(path) != version)
					return jsonResponse(404, "Image changed", k404NotFound);
				if (side) response->addHeader("X-Image-Preview", "source");
				response->setContentTypeString(mime);
			}
			if (part) {
				response->setStatusCode(k206PartialContent);
				response->addHeader("Content-Range", part->contentRange);
			}
			if (!privacy) response->addHeader("Accept-Ranges", "bytes");
			response->addHeader("X-Content-Type-Options", "nosniff");
		}
		response->addHeader("ETag", etag);
		response->addHeader("Cache-Control", privacy
			? "no-store, max-age=0" : "private, max-age=31536000, immutable");
		return response;
	}

	void schedulePrivacyUploadCleanup(
		const drogon::HttpRequestPtr& request,
		const std::filesystem::path& destination) {
		if (request->getParameter("privacy") != "1") return;
		// 隐私媒体即使后续 WebSocket 投递失败，也必须有独立的清理兜底。
		const auto tag = api::thumbnail::version(destination);
        drogon::app().getLoop()->runAfter(300, [destination,tag]() {
            std::error_code ec;
            if (std::filesystem::exists(destination, ec)) {
                try {
                    if (api::thumbnail::version(destination) == tag)
                        std::filesystem::remove(destination,ec);
                } catch (...) { return; }
            }
            if (!ec) api::thumbnail::forgetPrivate(tag, destination);
        });
	}
    std::filesystem::path storeUpload(const drogon::HttpRequestPtr& req,
        const std::filesystem::path& logical, std::string_view bytes,
        const std::function<void(const drogon::HttpResponsePtr&)>& callback) {
        const bool privacy = req->getParameter("privacy") == "1";
        const auto saved = media::storage().save({{logical, bytes}},
            privacy ? media::Storage::Protect(api::thumbnail::markPrivate) : media::Storage::Protect{});
        if (saved.outcome == media::Outcome::saved) {
            schedulePrivacyUploadCleanup(req, saved.files.front());
            return saved.files.front();
        }
        if (saved.outcome == media::Outcome::full)
            callback(jsonResponse(507, media::fullMessage, drogon::k507InsufficientStorage));
        else if (saved.outcome == media::Outcome::conflict)
            callback(jsonResponse(409, "Media name already in use", drogon::k409Conflict));
        else callback(jsonResponse(500, "Media save failed", drogon::k500InternalServerError));
        return {};
    }
}

namespace api {

	void FilesController::upLoadFile(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback) {
		auto contentType = req->getContentType();
		std::string request_file_root = "./ImageData";
		//户id
		std::string filename = req->getParameter("userName");
		if (contentType == CT_APPLICATION_OCTET_STREAM ||
			contentType == CT_TEXT_PLAIN ||
			contentType == CT_APPLICATION_JSON) {
			const auto& fileData = req->getBody();

			bool success = FileService::uploadFile(request_file_root, filename, std::string(fileData));

			Json::Value json;
			if (success) {
				json["code"] = 200;
				json["message"] = "File uploaded successfully";
			}
			else {
				json["code"] = 500;
				json["message"] = "Failed to write file";
			}

			auto resp = HttpResponse::newHttpJsonResponse(json);
			callback(resp);
			return;
		}

		if (contentType == CT_MULTIPART_FORM_DATA) {
			MultiPartParser parser;
			int result = parser.parse(req);
			if (result != 0) {
				Json::Value json;
				json["code"] = 400;
				json["message"] = "Failed to parse multipart/form-data request";
				auto resp = HttpResponse::newHttpJsonResponse(json);
				callback(resp);
				return;
			}

			const auto& files = parser.getFiles();
			if (files.empty()) {
				Json::Value json;
				json["code"] = 400;
				json["message"] = "No files uploaded";
				auto resp = HttpResponse::newHttpJsonResponse(json);
				callback(resp);
				return;
			}

			const auto& uploadedFile = files[0];
			std::string customPath = request_file_root + "/" + filename;
			int ret = uploadedFile.save(customPath);

			if (ret != 0) {
				Json::Value json;
				json["code"] = 500;
				json["message"] = "Failed to save file";
				auto resp = HttpResponse::newHttpJsonResponse(json);
				callback(resp);
				return;
			}

			Json::Value json;
			json["code"] = 200;
			json["message"] = "File uploaded successfully";
			auto resp = HttpResponse::newHttpJsonResponse(json);
			callback(resp);
			return;
		}

		Json::Value json;
		json["code"] = 400;
		json["message"] = "Unsupported Content-Type";
		auto resp = HttpResponse::newHttpJsonResponse(json);
		callback(resp);
	}



	void FilesController::downloadFile(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback) {

		auto fileDir = "./ImageData/" + req->getParameter("userid");
		auto fileName = req->getParameter("imageName");
		// 获取文件路径
		auto filePathOpt = FileService::getFilePath(fileDir, fileName);
		if (!filePathOpt.has_value()) {
			Json::Value json;
			json["code"] = 404;
			json["message"] = "File not found";
			auto resp = HttpResponse::newHttpJsonResponse(json);
			callback(resp);
			return;
		}

		// 获取文件大小
		auto filePath = filePathOpt.value();
		auto fileSize = std::filesystem::file_size(filePath);

		// 解析 Range 请求头
		auto rangeHeader = req->getHeader("Range");
		auto rangeOpt = FileService::parseRangeHeader(rangeHeader, fileSize);
		//判断rangeHeader格式(bytes=0-1023)是否规范和要获取的大小范围是否合法
		if (!rangeOpt.has_value()) {
			auto resp = HttpResponse::newHttpResponse(
				drogon::k416RequestedRangeNotSatisfiable,
				drogon::CT_TEXT_PLAIN);
			callback(resp);
			return;
		}

		auto [start, end] = rangeOpt.value();
		//若不带rangeOpt头则默认为完整下载
		if (rangeHeader.empty()) {
			// 返回完整文件：HTTP 200 状态码
			// 返回完整文件
			auto resp = HttpResponse::newFileResponse(filePath);
			resp->setContentTypeCode(drogon::CT_APPLICATION_OCTET_STREAM);
			resp->addHeader("Accept-Ranges", "bytes");
			callback(resp);
			return;
		}

		// 读取分片数据
		auto chunkOpt = FileService::readFileRange(fileDir, fileName, start, end);
		if (!chunkOpt.has_value()) {
			auto resp = HttpResponse::newHttpResponse(
				drogon::k404NotFound,
				drogon::CT_TEXT_PLAIN);
			callback(resp);
			return;
		}

		auto [data, totalSize] = chunkOpt.value();

		// 构造响应
		//构造分片响应：HTTP 206 状态码（部分内容成功）
		auto resp = HttpResponse::newHttpResponse(
			drogon::k206PartialContent,
			drogon::CT_APPLICATION_OCTET_STREAM);

		resp->addHeader("Content-Range",
			"bytes " + std::to_string(start) + "-" +
			std::to_string(end) + "/" + std::to_string(totalSize));
		resp->addHeader("Accept-Ranges", "bytes");
		resp->setBody(data);
		callback(resp);
	}
	//下载图片
	void FilesController::loadImage(const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto fileName = req->getParameter("imageName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(fileName)) {
			callback(jsonResponse(400, "Invalid image path", drogon::k400BadRequest));
			return;
		}

		const auto filePath = req->attributes()->get<std::filesystem::path>("authorized-media");
		if (filePath.empty()) {
			callback(jsonResponse(404, "File not found", drogon::k404NotFound));
			return;
		}


		std::ifstream input(filePath, std::ios::binary);
		char header[16]{};
		input.read(header, sizeof(header));
		const auto mime = detectImageMime(std::string_view(header, static_cast<std::size_t>(input.gcount())));
		if (mime.empty()) {
			callback(jsonResponse(415, "Unsupported image format", drogon::k415UnsupportedMediaType));
			return;
		}

		serveImage(req, filePath, mime, std::move(callback));
	}

	void serveImage(const HttpRequestPtr& req, const std::filesystem::path& filePath,
		const std::string& mime, std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto side = req->getParameter("thumb") == "1"
			? thumbnail::sideFor(req->getParameter("side")) : 0u;
		const bool privacy = req->getParameter("privacy") == "1";
		// Serialize CPU-heavy scaling off the event loop that also handles chat
		// and arena traffic. Repeated requests reuse the first worker's result.
		if (side && previewWorker().getTaskCount() >= 256) {
			callback(jsonResponse(503, "Image preview queue full", k503ServiceUnavailable));
			return;
		}
		const auto queued = std::chrono::steady_clock::now();
		auto serve = [filePath, mime, side, queued, privacy, validator = req->getHeader("If-None-Match"),
		              range = req->getHeader("Range"), ifRange = req->getHeader("If-Range"),
		              send = std::move(callback)] {
			HttpResponsePtr response;
			try {
				using namespace std::chrono;
				const auto start = steady_clock::now();
				response = imageResponse(filePath, mime, side, privacy, validator, range, ifRange);
				if (side) {
					response->addHeader("X-Preview-Queue-Ms",
						std::to_string(duration_cast<milliseconds>(start-queued).count()));
					response->addHeader("X-Preview-Work-Ms",
						std::to_string(duration_cast<milliseconds>(steady_clock::now()-start).count()));
				}
			} catch (const std::filesystem::filesystem_error&) {
				response = jsonResponse(404, "Image not available", k404NotFound);
			} catch (const std::exception&) {
				response = jsonResponse(503, "Image temporarily unavailable", k503ServiceUnavailable);
			}
			send(response);
		};
		if (!side) {
			serve();
			return;
		}
		previewWorker().runTaskInQueue(std::move(serve));
	}

	void warmPreview(const std::filesystem::path& path, unsigned side) noexcept {
		try {
			// Foreground requests take precedence over speculative work.
			if (previewWorker().getTaskCount() >= 2) return;
			previewWorker().runTaskInQueue([path, side] {
				try {
					const auto tag = thumbnail::version(path);
					if (!thumbnail::isPrivate(tag, path)) thumbnail::jpeg(path, tag, false, side);
				} catch (...) {} // Replacement, expiry or cache failure is harmless.
			});
		} catch (...) {}
	}
	// - userName: 用户名
	// - imageName: 带扩展名的图片名
	// - file: 图片二进制内容
	void FilesController::upLoadImage(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto requestedName = req->getParameter("imageName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(requestedName)) {
			callback(jsonResponse(105, "Invalid image path", drogon::k400BadRequest));
			return;
		}

		auto contentType = req->getContentType();
		if (contentType == CT_MULTIPART_FORM_DATA) {
			MultiPartParser parser;
			int result = parser.parse(req);
			if (result != 0) {
				callback(jsonResponse(101, "Failed to parse multipart/form-data request", drogon::k400BadRequest));
				return;
			}

			const auto& files = parser.getFiles();
			if (files.size() != 1) {
				callback(jsonResponse(102, "Exactly one image is required", drogon::k400BadRequest));
				return;
			}

			const auto& uploadedFile = files[0];
			const bool moment = isMomentPhoto(ownerId, requestedName);
			if (!imageSizeAllowed(uploadedFile.fileLength(), moment)) {
				callback(jsonResponse(106, moment ? "Moment image must be between 1 byte and 50 MB"
					: "Image must be between 1 byte and 5 MB", drogon::k413RequestEntityTooLarge));
				return;
			}
			if (uploadedFile.getFileName() != requestedName) {
				callback(jsonResponse(107, "Image name mismatch", drogon::k400BadRequest));
				return;
			}

			const auto mime = detectImageMime(uploadedFile.fileContent());
			if (mime.empty()) {
				callback(jsonResponse(108, "Only JPEG, PNG and WebP images are supported", drogon::k415UnsupportedMediaType));
				return;
			}

			const auto saved = storeUpload(req, kImageRoot / ownerId / requestedName, uploadedFile.fileContent(), callback);
			if (saved.empty()) return;
			if (req->getParameter("privacy") != "1") warmPreview(saved, thumbnail::uploadSide(requestedName));
			Json::Value json;
			json["code"] = 100;
			json["message"] = "File uploaded successfully";
			json["imageName"] = requestedName;
			json["mimeType"] = mime;
			json["byteSize"] = static_cast<Json::UInt64>(uploadedFile.fileLength());
			auto resp = HttpResponse::newHttpJsonResponse(json);
			resp->setStatusCode(drogon::k200OK);
			callback(resp);
			return;
		}
		callback(jsonResponse(104, "Unsupported Content-Type", drogon::k415UnsupportedMediaType));
	}

	void FilesController::loadVideo(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto videoName = req->getParameter("videoName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(videoName)) {
			callback(jsonResponse(400, "Invalid video path", drogon::k400BadRequest));
			return;
		}

		const auto filePath = req->attributes()->get<std::filesystem::path>("authorized-media").string();
		if (filePath.empty()) {
			callback(jsonResponse(404, "Video not found", drogon::k404NotFound));
			return;
		}

		std::ifstream input(filePath, std::ios::binary);
		char header[16]{};
		input.read(header, sizeof(header));
		const auto mime = detectVideoMime(
			videoName,
			std::string_view(header, static_cast<std::size_t>(input.gcount())));
		if (mime.empty()) {
			callback(jsonResponse(415, "Unsupported video format", drogon::k415UnsupportedMediaType));
			return;
		}

		callback(rangedMedia(req,filePath,mime));
	}

	void FilesController::upLoadVideo(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto requestedName = req->getParameter("videoName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(requestedName)) {
			callback(jsonResponse(105, "Invalid video path", drogon::k400BadRequest));
			return;
		}
		if (req->getContentType() != CT_MULTIPART_FORM_DATA) {
			callback(jsonResponse(104, "Unsupported Content-Type", drogon::k415UnsupportedMediaType));
			return;
		}

		MultiPartParser parser;
		if (parser.parse(req) != 0) {
			callback(jsonResponse(101, "Failed to parse video upload", drogon::k400BadRequest));
			return;
		}
		const auto& files = parser.getFiles();
		if (files.size() != 1) {
			callback(jsonResponse(102, "Exactly one video is required", drogon::k400BadRequest));
			return;
		}

		const auto& video = files[0];
		if (video.fileLength() == 0 || video.fileLength() > kMaxVideoBytes) {
			callback(jsonResponse(106, "Video must be between 1 byte and 300 MB", drogon::k413RequestEntityTooLarge));
			return;
		}
		if (video.getFileName() != requestedName) {
			callback(jsonResponse(107, "Video name mismatch", drogon::k400BadRequest));
			return;
		}
		const auto mime = detectVideoMime(requestedName, video.fileContent());
		if (mime.empty()) {
			callback(jsonResponse(108, "Only MP4, M4V and MOV videos are supported", drogon::k415UnsupportedMediaType));
			return;
		}

		const auto saved = storeUpload(req, kVideoRoot / ownerId / requestedName, video.fileContent(), callback);
		if (saved.empty()) return;
		Json::Value json;
		json["code"] = 100;
		json["message"] = "Video uploaded successfully";
		json["videoName"] = requestedName;
		json["mimeType"] = mime;
		json["byteSize"] = static_cast<Json::UInt64>(video.fileLength());
		auto response = HttpResponse::newHttpJsonResponse(json);
		response->setStatusCode(drogon::k200OK);
		callback(response);
	}

	void FilesController::loadAudio(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto audioName = req->getParameter("audioName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(audioName)) {
			callback(jsonResponse(400, "Invalid audio path", drogon::k400BadRequest));
			return;
		}
		const auto filePath = req->attributes()->get<std::filesystem::path>("authorized-media").string();
		if (filePath.empty()) {
			callback(jsonResponse(404, "Audio not found", drogon::k404NotFound));
			return;
		}
		std::ifstream input(filePath, std::ios::binary);
		char header[16]{};
		input.read(header, sizeof(header));
		const auto mime = detectAudioMime(
			audioName,
			std::string_view(header, static_cast<std::size_t>(input.gcount())));
		if (mime.empty()) {
			callback(jsonResponse(415, "Unsupported audio format", drogon::k415UnsupportedMediaType));
			return;
		}
		auto response = HttpResponse::newFileResponse(
			filePath, "", drogon::CT_CUSTOM, mime, req);
		response->addHeader("Accept-Ranges", "bytes");
		response->addHeader("Cache-Control", (req->attributes()->get<bool>("private-media") || req->getParameter("privacy") == "1")
			? "no-store, max-age=0" : "private, max-age=31536000, immutable");
		response->addHeader("X-Content-Type-Options", "nosniff");
		callback(response);
	}

	void FilesController::upLoadAudio(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto requestedName = req->getParameter("audioName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(requestedName)) {
			callback(jsonResponse(105, "Invalid audio path", drogon::k400BadRequest));
			return;
		}
		if (req->getContentType() != CT_MULTIPART_FORM_DATA) {
			callback(jsonResponse(104, "Unsupported Content-Type", drogon::k415UnsupportedMediaType));
			return;
		}
		MultiPartParser parser;
		if (parser.parse(req) != 0) {
			callback(jsonResponse(101, "Failed to parse audio upload", drogon::k400BadRequest));
			return;
		}
		const auto& files = parser.getFiles();
		if (files.size() != 1) {
			callback(jsonResponse(102, "Exactly one audio file is required", drogon::k400BadRequest));
			return;
		}
		const auto& audio = files[0];
		if (audio.fileLength() == 0 || audio.fileLength() > kMaxAudioBytes) {
			callback(jsonResponse(106, "Audio must be between 1 byte and 10 MB", drogon::k413RequestEntityTooLarge));
			return;
		}
		if (audio.getFileName() != requestedName) {
			callback(jsonResponse(107, "Audio name mismatch", drogon::k400BadRequest));
			return;
		}
		const auto mime = detectAudioMime(requestedName, audio.fileContent());
		if (mime.empty()) {
			callback(jsonResponse(108, "Only M4A/AAC audio is supported", drogon::k415UnsupportedMediaType));
			return;
		}
		const auto saved = storeUpload(req, kAudioRoot / ownerId / requestedName, audio.fileContent(), callback);
		if (saved.empty()) return;
		Json::Value json;
		json["code"] = 100;
		json["message"] = "Audio uploaded successfully";
		json["audioName"] = requestedName;
		json["mimeType"] = mime;
		json["byteSize"] = static_cast<Json::UInt64>(audio.fileLength());
		auto response = HttpResponse::newHttpJsonResponse(json);
		response->setStatusCode(drogon::k200OK);
		callback(response);
	}

	void FilesController::loadChatFile(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto fileName = req->getParameter("fileName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(fileName)) {
			callback(jsonResponse(400, "Invalid file path", drogon::k400BadRequest));
			return;
		}
		const auto filePath = req->attributes()->get<std::filesystem::path>("authorized-media").string();
		if (filePath.empty()) {
			callback(jsonResponse(404, "File not found", drogon::k404NotFound));
			return;
		}
		callback(rangedMedia(req,filePath,"application/octet-stream"));
	}

	void FilesController::upLoadChatFile(const HttpRequestPtr& req,
		std::function<void(const HttpResponsePtr&)>&& callback)
	{
		const auto ownerId = req->getParameter("userName");
		const auto requestedName = req->getParameter("fileName");
		if (!isSafePathSegment(ownerId) || !isSafePathSegment(requestedName)) {
			callback(jsonResponse(105, "Invalid file path", drogon::k400BadRequest));
			return;
		}
		if (req->getContentType() != CT_MULTIPART_FORM_DATA) {
			callback(jsonResponse(104, "Unsupported Content-Type", drogon::k415UnsupportedMediaType));
			return;
		}
		MultiPartParser parser;
		if (parser.parse(req) != 0) {
			callback(jsonResponse(101, "Failed to parse file upload", drogon::k400BadRequest));
			return;
		}
		const auto& files = parser.getFiles();
		if (files.size() != 1) {
			callback(jsonResponse(102, "Exactly one file is required", drogon::k400BadRequest));
			return;
		}
		const auto& file = files[0];
		if (file.fileLength() == 0 || file.fileLength() > kMaxChatFileBytes) {
			callback(jsonResponse(106, "File must be between 1 byte and 300 MB", drogon::k413RequestEntityTooLarge));
			return;
		}
		if (file.getFileName() != requestedName) {
			callback(jsonResponse(107, "File name mismatch", drogon::k400BadRequest));
			return;
		}

		const auto saved = storeUpload(req, kChatFileRoot / ownerId / requestedName, file.fileContent(), callback);
		if (saved.empty()) return;
		Json::Value json;
		json["code"] = 100;
		json["message"] = "File uploaded successfully";
		json["fileName"] = requestedName;
		json["byteSize"] = static_cast<Json::UInt64>(file.fileLength());
		auto response = HttpResponse::newHttpJsonResponse(json);
		response->setStatusCode(drogon::k200OK);
		callback(response);
	}
}

namespace api {
HttpResponsePtr rangedMedia(const HttpRequestPtr& req, const std::filesystem::path& path,
                            const std::string& mime) {
    try {
        const auto size=std::filesystem::file_size(path);
        const bool sensitive=req->attributes()->get<bool>("private-media") || req->getParameter("privacy")=="1";
        const auto digest=sensitive?std::string():media::verifiedDigest(path);
        const auto tag=digest.empty()?thumbnail::version(path):"\"sha256-"+digest+"\"";
        const auto range=transfer::selectRange(size,req->getHeader("Range"),req->getHeader("If-Range"),tag);
        HttpResponsePtr response;
        if (range.status==416) {
            response=HttpResponse::newHttpResponse();
            response->setStatusCode(k416RequestedRangeNotSatisfiable);
            response->addHeader("Content-Range","bytes *" "/"+std::to_string(size));
        } else {
            response=HttpResponse::newFileResponse(path.string(),range.offset,range.length,false);
            if (response->statusCode()>=k400BadRequest) return response;
            response->setContentTypeString(mime);
            if (range.status==206) {
                response->setStatusCode(k206PartialContent);
                response->addHeader("Content-Range","bytes "+std::to_string(range.offset)+"-"+
                    std::to_string(range.offset+range.length-1)+"/"+std::to_string(size));
            }
        }
        if (!sensitive) response->addHeader("ETag",tag);
        if (!digest.empty()) response->addHeader("X-Content-SHA256",digest);
        response->addHeader("Accept-Ranges","bytes");
        response->addHeader("Cache-Control",sensitive?"no-store, max-age=0":"private, no-cache, no-transform");
        response->addHeader("X-Content-Type-Options","nosniff");
        return response;
    } catch (...) {
        return jsonResponse(503,"Media unavailable",k503ServiceUnavailable);
    }
}

namespace {
HttpResponsePtr transferError(int code) {
    return jsonResponse(code,code==507?media::fullMessage:"Transfer rejected",static_cast<HttpStatusCode>(code));
}
HttpResponsePtr transferRequest(const HttpRequestPtr& req) {
    const auto actor=req->attributes()->get<std::string>("verified-actor");
    const auto kind=req->getParameter("kind"), name=req->getParameter("name");
    const auto digest=req->getHeader("X-File-SHA256");
    const auto op=req->getParameter("op");
    const auto group=access_policy::groupNumber(req->getParameter("groupId"));
    const int type=kind=="groupFile"?1:kind=="album"?2:0;
    const bool video=kind=="video" || type==2;
    if (actor.empty() || actor!=req->getParameter("userName") || !isSafePathSegment(actor) ||
        req->getParameter("privacy")=="1") throw 403;
    if (!transfer::digestValid(digest) || (!type && kind!="file" && kind!="video") ||
        (type ? !access_policy::safeSegment(name) : !isSafePathSegment(name))) throw 400;
    const auto dot=name.find_last_of('.');
    const auto ext=dot==std::string::npos?std::string{}:lowercase(name.substr(dot));
    if (video && ext!=".mp4" && ext!=".m4v" && ext!=".mov") throw 415;
    if (type && (!group || !GroupMemberDao().isUserInGroup(group,actor))) throw 403;
    transfer::Size total=0,offset=0;
    if (!transfer::number(req->getParameter("size"),total) || !total ||
        !transfer::number(req->getParameter("offset"),offset)) throw 400;
    if (total>transfer::limit) throw 413;
    if (offset>total || (op=="finish" && offset!=total)) throw 400;
    using Action=media::Upload::Action;
    auto action=Action::status;
    if (op=="append") action=Action::append;
    else if (op=="finish") action=Action::finish;
    else if (op=="cancel") action=Action::cancel;
    else if (op!="status") throw 400;
    const auto body=req->body();
    if (action!=Action::append && !body.empty()) throw 400;
    if (action==Action::append && (body.empty() || body.size()>transfer::chunk)) throw 400;
    std::filesystem::path dest;
    if (type) {
        const auto request=req->getParameter("request");
        if (!transfer::digestValid(request)) throw 400;
        const auto stored=transfer::hash(actor+":"+request+":"+kind+":"+name);
        dest=std::filesystem::path("groupResourceData")/std::to_string(group)/(stored+(video?ext:".bin"));
    } else dest=(video?kVideoRoot:kChatFileRoot)/actor/name;
    const auto result=media::storage().transfer({dest,transfer::hash(actor),digest,total,offset,action,body,video});
    if (result.code!=100) throw result.code;
    Json::Value value;
    value["code"]=100;
    value["offset"]=Json::UInt64(result.offset);
    value["complete"]=!result.file.empty();
    if (action==Action::finish && !result.file.empty()) {
        if (type) value["data"]=GroupResourceController::commitTransfer(group,type,actor,name,result.file);
        value["sha256"]=digest;
    }
    return HttpResponse::newHttpJsonResponse(value);
}
}
void FilesController::driveFile(const HttpRequestPtr& req,std::function<void(const HttpResponsePtr&)>&& cb) {
    HttpResponsePtr response;
    try {
        drive::Access access;
        auto vault=req->getHeader("X-Vault-Proof");
        auto path=drive::Service::download(req->attributes()->get<std::string>("verified-actor"),
            req->getParameter("id"),req->getParameter("share"),req->getHeader("X-Drive-Grant"),&access,vault);
        if(!vault.empty()){
            if(req->getParameter("thumb")=="1") throw 403;
            response=rangedMedia(req,path,"application/octet-stream");
            response->addHeader("Cache-Control","private, no-store");
        }else if(!access.key.empty()){
            const auto tag="\"sha256-"+access.digest+"\"";
            auto r=transfer::selectRange(access.size,req->getHeader("Range"),req->getHeader("If-Range"),tag);
            if(r.status==416){
                response=HttpResponse::newHttpResponse();
                response->setStatusCode(k416RequestedRangeNotSatisfiable);
                response->addHeader("Content-Range","bytes */"+std::to_string(access.size));
            }else{
                auto reader=std::make_shared<drive::sealed::Reader>(path,access.key,access.size);
                std::string mime="application/octet-stream";
                if(req->getParameter("thumb")=="1"){
                    if(access.size>64ULL*1024*1024)throw 413;
                    mime=detectImageMime(reader->read(0,(std::min<std::uint64_t>)(16,access.size)));
                    if(mime.empty())throw 415;
                }
                response=HttpResponse::newStreamResponse([reader,pos=r.offset,left=r.length](char* buf,size_t len) mutable ->size_t{
                    if(!buf||!left)return 0;
                    try{
                        auto piece=reader->read(pos,(std::min<transfer::Size>)(left,len));
                        std::copy(piece.begin(),piece.end(),buf);
                        pos+=piece.size();left-=piece.size();return piece.size();
                    }catch(...){return 0;}
                });
                response->setContentTypeString(mime);
                response->addHeader("Content-Length",std::to_string(r.length));
                if(r.status==206){
                    response->setStatusCode(k206PartialContent);
                    response->addHeader("Content-Range","bytes "+std::to_string(r.offset)+"-"+std::to_string(r.offset+r.length-1)+"/"+std::to_string(access.size));
                }
            }
            response->addHeader("ETag",tag);
            response->addHeader("X-Content-SHA256",access.digest);
            response->addHeader("Accept-Ranges","bytes");
            response->addHeader("Cache-Control","private, no-cache, no-transform");
            response->addHeader("X-Content-Type-Options","nosniff");
        }else if(req->getParameter("thumb")=="1"){
            if(std::filesystem::file_size(path)>64ULL*1024*1024)throw 413;
            std::ifstream input(path,std::ios::binary);
            char data[16]{};
            input.read(data,sizeof(data));
            auto mime=detectImageMime(std::string_view(data,static_cast<size_t>(input.gcount())));
            if(mime.empty())throw 415;
            serveImage(req,path,mime,std::move(cb));
            return;
        }
        else response=rangedMedia(req,path,"application/octet-stream");
        if(req->getParameter("thumb")!="1")response->addHeader("Content-Disposition","attachment");
    } catch(int code){response=transferError(code);}
    catch(...){response=transferError(503);}
    cb(response);
}
void FilesController::transferFile(const HttpRequestPtr& req,
                                  std::function<void(const HttpResponsePtr&)>&& callback) {
    // Bounded admission; hashing a multi-GB upload must not starve the IO loop or appends.
    static trantor::ConcurrentTaskQueue chunks(4,"upload-io"), commits(2,"upload-verify");
    static std::atomic<unsigned> queued{0};
    if (req->body().size()>transfer::chunk) {callback(transferError(413));return;}
    if (++queued>24) {--queued;callback(transferError(429));return;}
    auto& worker=req->getParameter("op")=="finish"?commits:chunks;
    worker.runTaskInQueue([req,cb=std::move(callback)] {
        HttpResponsePtr response;
        try {
            if(req->getParameter("kind")=="drive"){
                Json::Value b;
                for(auto key:{"request","size","name","parent","offset","op"})b[key]=req->getParameter(key);
                b["digest"]=req->getHeader("X-File-SHA256");
                b["vault"]=req->getHeader("X-Vault-Proof");
                response=HttpResponse::newHttpJsonResponse(drive::Service::upload(b,
                    req->attributes()->get<std::string>("verified-actor"),req->body(),req->getHeader("X-Drive-Grant")));
            } else response=transferRequest(req);
        }
        catch (int code) { response=transferError(code); }
        catch (...) { response=transferError(503); }
        --queued;
        cb(response);
    });
}
}
