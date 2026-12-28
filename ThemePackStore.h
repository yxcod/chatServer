#pragma once
#include "PointsModel.h"
#include "EncryptUtil.h"
#include <json/json.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
// Load Winsock 2 before Windows.h can introduce legacy Winsock declarations.
#include <winsock2.h>
#include <windows.h>
#endif

namespace theme_packs {

inline constexpr std::uint64_t kMaxManifestBytes = 128ULL * 1024;
inline constexpr std::uint64_t kMaxAssetBytes = 8ULL * 1024 * 1024;
inline constexpr std::size_t kMaxFilesPerPack = 48;

inline std::filesystem::path executableDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (len > 0) {
        return std::filesystem::path(buf).parent_path();
    }
#endif
    std::error_code ec;
    return std::filesystem::current_path(ec);
}

inline std::filesystem::path rootDir() {
#ifdef _WIN32
    // Preserve Unicode directory names and reject incomplete values.
    std::vector<wchar_t> env(32768);
    const DWORD length = GetEnvironmentVariableW(
        L"BIGCHAT_THEME_PACK_DIR", env.data(), static_cast<DWORD>(env.size()));
    const std::filesystem::path p = length > 0 && length < env.size()
        ? env.data() : L"";
#else
    const char* env = std::getenv("BIGCHAT_THEME_PACK_DIR");
    const std::filesystem::path p(env ? env : "");
#endif
    if (!p.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }
    std::error_code ec;
    const auto exePack = executableDir() / "theme_packs";
    if (std::filesystem::exists(exePack, ec)) return exePack;
    const auto cwdPack = std::filesystem::current_path(ec) / "theme_packs";
    if (std::filesystem::exists(cwdPack, ec)) return cwdPack;
    std::filesystem::create_directories(exePack, ec);
    return exePack;
}

inline bool validPackId(const std::string& id) {
    if (id.empty() || id.size() > 48) return false;
    const unsigned char first = static_cast<unsigned char>(id.front());
    if (!((first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'))) return false;
    for (unsigned char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

inline std::string lowerExt(const std::string& path) {
    const auto dot = path.rfind('.');
    if (dot == std::string::npos) return {};
    std::string ext = path.substr(dot);
    for (auto& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext;
}

inline std::string mimeForExt(const std::string& ext) {
    if (ext == ".webp") return "image/webp";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    return {};
}

inline bool validRelFile(const std::string& rel) {
    if (rel.empty() || rel.size() > 120) return false;
    if (rel.front() == '/' || rel.back() == '/' || rel.find("..") != std::string::npos) return false;
    int slashes = 0;
    for (unsigned char c : rel) {
        if (c == '/') {
            if (++slashes > 1) return false;
            continue;
        }
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    if (slashes == 1) {
        const auto pos = rel.find('/');
        const auto dir = rel.substr(0, pos);
        const auto file = rel.substr(pos + 1);
        if (file.empty() || file.front() == '.') return false;
        if (dir != "icons" && dir != "particles" && dir != "ornaments") return false;
    } else if (rel.front() == '.') {
        return false;
    }
    return !mimeForExt(lowerExt(rel)).empty();
}

inline bool readBinaryFile(const std::filesystem::path& path, std::uint64_t maxBytes, std::string& out) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0 || sz > maxBytes) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.read(out.data(), static_cast<std::streamsize>(sz));
    return in.good() || static_cast<std::uint64_t>(in.gcount()) == sz;
}

inline std::string base64Encode(const std::string& input) {
    static const char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i < input.size()) {
        const std::uint32_t a = static_cast<unsigned char>(input[i++]);
        const bool hasB = i < input.size();
        const std::uint32_t b = hasB ? static_cast<unsigned char>(input[i++]) : 0;
        const bool hasC = i < input.size();
        const std::uint32_t c = hasC ? static_cast<unsigned char>(input[i++]) : 0;
        const std::uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back(hasB ? kTable[(triple >> 6) & 0x3F] : '=');
        out.push_back(hasC ? kTable[triple & 0x3F] : '=');
    }
    return out;
}

struct PackFile {
    std::string path;
    std::uint64_t size = 0;
    std::string sha256;
};

struct ScannedPack {
    std::string packId;
    int version = 1;
    int suggestedSuiteId = 0;
    int matchedSuiteId = 0;
    std::string name;
    std::string tagline;
    std::string badge;
    int bundlePrice = 688;
    int sortOrder = 100;
    std::array<int, 5> piecePrices{218, 168, 128, 138, 108};
    std::array<std::string, 5> pieceNames{};
    std::string wallpaperRel;
    std::string wallpaperUrl;
    std::string packHash;
    std::string syncState = "new"; // "new", "updateAvailable", "synced"
    std::string error;
    Json::Value themeObj{Json::objectValue};
    std::vector<PackFile> files;
    std::uint64_t totalBytes = 0;
    int iconCount = 0;
    int particleCount = 0;
    int ornamentCount = 0;
};

inline bool resolveFile(const std::string& packId, const std::string& relPath,
                        std::filesystem::path& outPath, std::string& outMime) {
    if (!validPackId(packId) || !validRelFile(relPath)) return false;
    const auto mime = mimeForExt(lowerExt(relPath));
    if (mime.empty()) return false;
    std::error_code ec;
    const auto packRoot = std::filesystem::weakly_canonical(rootDir() / packId, ec);
    if (ec || !std::filesystem::is_directory(packRoot, ec)) return false;
    const auto target = std::filesystem::weakly_canonical(packRoot / relPath, ec);
    if (ec || !std::filesystem::is_regular_file(target, ec)) return false;
    const auto rootStr = packRoot.generic_string();
    const auto targetStr = target.generic_string();
    if (targetStr.size() <= rootStr.size() + 1 ||
        targetStr.compare(0, rootStr.size(), rootStr) != 0 ||
        targetStr[rootStr.size()] != '/') {
        return false;
    }
    const auto sz = std::filesystem::file_size(target, ec);
    if (ec || sz == 0 || sz > kMaxAssetBytes) return false;
    outPath = target;
    outMime = mime;
    return true;
}

inline bool loadOnePack(const std::string& packId, ScannedPack& out) {
    out = ScannedPack{};
    out.packId = packId;
    if (!validPackId(packId)) {
        out.error = u8"文件夹名仅支持小写字母、数字、下划线和短横线";
        return false;
    }
    const auto packDir = rootDir() / packId;
    const auto manifestPath = packDir / "manifest.json";
    std::string rawManifest;
    if (!readBinaryFile(manifestPath, kMaxManifestBytes, rawManifest)) {
        out.error = u8"缺少有效的 manifest.json";
        return false;
    }
    Json::CharReaderBuilder rb;
    Json::Value root;
    std::string parseErr;
    std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
    if (!reader->parse(rawManifest.data(), rawManifest.data() + rawManifest.size(), &root, &parseErr) ||
        !root.isObject()) {
        out.error = u8"manifest.json 格式错误";
        return false;
    }
    out.name = root["name"].isString() ? root["name"].asString() : "";
    if (out.name.empty() || out.name.size() > 64) {
        out.error = u8"manifest.json 缺少合法的 name 字段";
        return false;
    }
    out.tagline = root["tagline"].isString() ? root["tagline"].asString() : "";
    if (out.tagline.size() > 128) out.tagline.resize(128);
    out.badge = root["badge"].isString() ? root["badge"].asString() : u8"全新首发";
    if (out.badge.size() > 32) out.badge.resize(32);
    out.version = root["version"].isInt() ? (std::max)(1, (std::min)(root["version"].asInt(), 999999)) : 1;
    out.suggestedSuiteId = root["suiteId"].isInt()
        ? (std::max)(0, (std::min)(root["suiteId"].asInt(), points::maxSuiteId))
        : 0;
    out.bundlePrice = root["bundlePrice"].isInt()
        ? (std::max)(1, (std::min)(root["bundlePrice"].asInt(), 1000000))
        : 688;
    out.sortOrder = root["sortOrder"].isInt()
        ? (std::max)(0, (std::min)(root["sortOrder"].asInt(), 100000))
        : 100;

    static const char* suffixes[5] = {u8"配色", u8"壁纸", u8"气泡", u8"头像框", u8"特效"};
    if (root["piecePrices"].isArray() && root["piecePrices"].size() == 5) {
        for (int k = 0; k < 5; ++k) {
            if (root["piecePrices"][k].isInt()) {
                const int v = root["piecePrices"][k].asInt();
                if (v >= 1 && v <= 1000000) out.piecePrices[k] = v;
            }
        }
    }
    for (int k = 0; k < 5; ++k) {
        std::string nm;
        if (root["pieceNames"].isArray() && root["pieceNames"].size() == 5 && root["pieceNames"][k].isString()) {
            nm = root["pieceNames"][k].asString();
        }
        if (nm.empty() || nm.size() > 48 || nm.find('|') != std::string::npos) {
            nm = out.name + suffixes[k];
        }
        out.pieceNames[k] = nm;
    }

    OpenSslEncryptUtil hasher;
    std::vector<std::string> relCandidates;
    std::error_code ec;
    // Collect top-level allowed image files and icons/, particles/, ornaments/ files.
    for (const auto& entry : std::filesystem::directory_iterator(packDir, ec)) {
        if (ec) break;
        const auto fname = entry.path().filename().string();
        if (entry.is_regular_file(ec)) {
            if (validRelFile(fname)) relCandidates.push_back(fname);
        } else if (entry.is_directory(ec) &&
                   (fname == "icons" || fname == "particles" || fname == "ornaments")) {
            std::error_code subEc;
            for (const auto& sub : std::filesystem::directory_iterator(entry.path(), subEc)) {
                if (subEc || !sub.is_regular_file(subEc)) continue;
                const auto rel = fname + "/" + sub.path().filename().string();
                if (validRelFile(rel)) relCandidates.push_back(rel);
            }
        }
    }
    std::sort(relCandidates.begin(), relCandidates.end());
    if (relCandidates.size() > kMaxFilesPerPack) relCandidates.resize(kMaxFilesPerPack);

    Json::Value iconsMap(Json::objectValue);
    Json::Value particlesArr(Json::arrayValue);
    Json::Value ornamentsMap(Json::objectValue);
    Json::Value filesArr(Json::arrayValue);

    std::string digestInput = "manifest:" + hasher.sha256Encrypt(rawManifest) + "\n";
    for (const auto& rel : relCandidates) {
        std::string bytes;
        if (!readBinaryFile(packDir / rel, kMaxAssetBytes, bytes)) continue;
        PackFile pf;
        pf.path = rel;
        pf.size = bytes.size();
        pf.sha256 = hasher.sha256Encrypt(bytes);
        out.totalBytes += pf.size;
        digestInput += pf.path + ":" + pf.sha256 + "\n";

        Json::Value fj(Json::objectValue);
        fj["path"] = pf.path;
        fj["size"] = Json::UInt64(pf.size);
        fj["sha256"] = pf.sha256;
        filesArr.append(fj);

        if (rel.rfind("icons/", 0) == 0) {
            const auto stem = rel.substr(6, rel.rfind('.') - 6);
            if (!stem.empty()) {
                iconsMap[stem] = rel;
                ++out.iconCount;
            }
        } else if (rel.rfind("particles/", 0) == 0) {
            particlesArr.append(rel);
            ++out.particleCount;
        } else if (rel.rfind("ornaments/", 0) == 0) {
            const auto stem = rel.substr(10, rel.rfind('.') - 10);
            if (!stem.empty()) {
                ornamentsMap[stem] = rel;
                ++out.ornamentCount;
            }
        }
        out.files.push_back(std::move(pf));
    }

    out.packHash = hasher.sha256Encrypt(digestInput).substr(0, 16);

    // Resolve wallpaper path inside pack (or fallback asset:/https:// URL from manifest).
    std::string requestedWall = root["wallpaper"].isString() ? root["wallpaper"].asString() : "";
    if (requestedWall.empty()) {
        for (const auto& pf : out.files) {
            if (pf.path.rfind("wallpaper.", 0) == 0) {
                requestedWall = pf.path;
                break;
            }
        }
    }
    bool wallInPack = false;
    for (const auto& pf : out.files) {
        if (pf.path == requestedWall) {
            wallInPack = true;
            break;
        }
    }
    if (wallInPack) {
        out.wallpaperRel = requestedWall;
        out.wallpaperUrl = "pack://" + packId + "/" + requestedWall;
    } else if (root["wallpaperUrl"].isString()) {
        const auto w = root["wallpaperUrl"].asString();
        if (w.rfind("asset:bg", 0) == 0 || w.rfind("https://", 0) == 0) {
            out.wallpaperUrl = w;
        }
    }

    out.themeObj = root["theme"].isObject() ? root["theme"] : Json::Value(Json::objectValue);
    Json::Value packMeta(Json::objectValue);
    packMeta["id"] = out.packId;
    packMeta["version"] = out.version;
    packMeta["hash"] = out.packHash;
    if (!out.wallpaperRel.empty()) packMeta["wallpaper"] = out.wallpaperRel;
    if (!iconsMap.empty()) packMeta["icons"] = iconsMap;
    if (!particlesArr.empty()) packMeta["particles"] = particlesArr;
    if (!ornamentsMap.empty()) packMeta["ornaments"] = ornamentsMap;
    packMeta["files"] = filesArr;
    out.themeObj["pack"] = packMeta;
    return true;
}

inline std::vector<ScannedPack> scanAll(const std::vector<points::StarSuiteCatalogModel>& existing) {
    // Map existing suites by packId (from theme_json.pack.id) and by suiteId.
    struct ExistingPackInfo {
        int suiteId = 0;
        int version = 0;
        std::string hash;
    };
    std::map<std::string, ExistingPackInfo> byPackId;
    std::map<int, ExistingPackInfo> bySuiteId;
    Json::CharReaderBuilder rb;
    for (const auto& s : existing) {
        ExistingPackInfo info;
        info.suiteId = s.suiteId;
        Json::Value t;
        std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
        std::string err;
        if (!s.themeJson.empty() &&
            reader->parse(s.themeJson.data(), s.themeJson.data() + s.themeJson.size(), &t, &err) &&
            t.isObject() && t["pack"].isObject()) {
            const auto& p = t["pack"];
            const auto pid = p["id"].isString() ? p["id"].asString() : "";
            info.version = p["version"].isInt() ? p["version"].asInt() : 0;
            info.hash = p["hash"].isString() ? p["hash"].asString() : "";
            if (!pid.empty()) byPackId[pid] = info;
        }
        bySuiteId[s.suiteId] = info;
    }

    std::vector<ScannedPack> out;
    std::error_code ec;
    const auto dir = rootDir();
    if (!std::filesystem::is_directory(dir, ec)) return out;
    std::vector<std::string> subdirs;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) continue;
        const auto name = entry.path().filename().string();
        if (!name.empty() && name.front() != '.') subdirs.push_back(name);
    }
    std::sort(subdirs.begin(), subdirs.end());

    for (const auto& packId : subdirs) {
        ScannedPack sp;
        if (loadOnePack(packId, sp)) {
            auto it = byPackId.find(sp.packId);
            if (it != byPackId.end()) {
                sp.matchedSuiteId = it->second.suiteId;
                sp.syncState = (it->second.hash == sp.packHash && it->second.version == sp.version)
                    ? "synced"
                    : "updateAvailable";
            } else if (sp.suggestedSuiteId > 0 && bySuiteId.count(sp.suggestedSuiteId)) {
                sp.matchedSuiteId = sp.suggestedSuiteId;
                sp.syncState = "updateAvailable";
            } else {
                sp.syncState = "new";
            }
        }
        out.push_back(std::move(sp));
    }
    return out;
}

inline Json::Value toJson(const ScannedPack& sp) {
    Json::Value v(Json::objectValue);
    v["packId"] = sp.packId;
    v["version"] = sp.version;
    v["suggestedSuiteId"] = sp.suggestedSuiteId;
    v["matchedSuiteId"] = sp.matchedSuiteId;
    v["name"] = sp.name;
    v["tagline"] = sp.tagline;
    v["badge"] = sp.badge;
    v["bundlePrice"] = sp.bundlePrice;
    v["sortOrder"] = sp.sortOrder;
    v["wallpaperUrl"] = sp.wallpaperUrl;
    v["wallpaperRel"] = sp.wallpaperRel;
    v["packHash"] = sp.packHash;
    v["syncState"] = sp.syncState;
    v["error"] = sp.error;
    v["totalBytes"] = Json::UInt64(sp.totalBytes);
    v["fileCount"] = static_cast<int>(sp.files.size());
    v["iconCount"] = sp.iconCount;
    v["particleCount"] = sp.particleCount;
    v["ornamentCount"] = sp.ornamentCount;
    for (int p : sp.piecePrices) v["piecePrices"].append(p);
    for (const auto& nm : sp.pieceNames) v["pieceNames"].append(nm);
    v["theme"] = sp.themeObj;
    return v;
}

} // namespace theme_packs
