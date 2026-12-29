#pragma once
#include "PointsModel.h"
#include "ThemePackStore.h"
#include <json/json.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#endif

namespace effect_packs {

inline constexpr std::uint64_t kMaxManifestBytes = 128ULL * 1024;
inline constexpr std::uint64_t kMaxAssetBytes = 8ULL * 1024 * 1024;
inline constexpr std::size_t kMaxFilesPerPack = 32;

inline std::filesystem::path rootDir() {
#ifdef _WIN32
    std::vector<wchar_t> env(32768);
    const DWORD length = GetEnvironmentVariableW(
        L"BIGCHAT_EFFECT_PACK_DIR", env.data(), static_cast<DWORD>(env.size()));
    const std::filesystem::path p = length > 0 && length < env.size()
        ? env.data() : L"";
#else
    const char* env = std::getenv("BIGCHAT_EFFECT_PACK_DIR");
    const std::filesystem::path p(env ? env : "");
#endif
    if (!p.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }
    std::error_code ec;
    const auto exePack = theme_packs::executableDir() / "effect_packs";
    if (std::filesystem::exists(exePack, ec)) return exePack;
    const auto cwdPack = std::filesystem::current_path(ec) / "effect_packs";
    if (std::filesystem::exists(cwdPack, ec)) return cwdPack;
    std::filesystem::create_directories(exePack, ec);
    return exePack;
}

inline bool validPackId(const std::string& id) {
    return theme_packs::validPackId(id) && id.size() <= 32;
}

inline std::string mimeForExt(const std::string& ext) {
    if (ext == ".webp") return "image/webp";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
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
        if (dir != "sprites" && dir != "particles") return false;
    } else if (rel.front() == '.') {
        return false;
    }
    return !mimeForExt(theme_packs::lowerExt(rel)).empty();
}

struct ScannedEffectPack {
    std::string packId;
    std::string effectId;
    int version = 1;
    std::string title;
    std::string tokenName;
    std::string subtitle;
    std::string badge;
    std::string category = "epic";
    std::string scene;
    std::string emoji;
    int price = 128;
    int sortOrder = 100;
    std::string thumbRel;
    std::string heroRel;
    std::string animRel;
    std::string packHash;
    std::string syncState = "new"; // "new" | "updateAvailable" | "synced"
    std::string error;
    Json::Value configObj{Json::objectValue};
    std::vector<theme_packs::PackFile> files;
    std::uint64_t totalBytes = 0;
    int particleCount = 0;
};

inline bool resolveFile(const std::string& packId, const std::string& relPath,
                        std::filesystem::path& outPath, std::string& outMime) {
    if (!validPackId(packId) || !validRelFile(relPath)) return false;
    const auto mime = mimeForExt(theme_packs::lowerExt(relPath));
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

inline bool loadOnePack(const std::string& packId, ScannedEffectPack& out) {
    out = ScannedEffectPack{};
    out.packId = packId;
    if (!validPackId(packId)) {
        out.error = u8"文件夹名仅支持小写字母、数字、下划线和短横线（32字符以内）";
        return false;
    }
    const auto packDir = rootDir() / packId;
    const auto manifestPath = packDir / "manifest.json";
    std::string rawManifest;
    if (!theme_packs::readBinaryFile(manifestPath, kMaxManifestBytes, rawManifest)) {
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

    out.effectId = root["effectId"].isString() ? root["effectId"].asString() : packId;
    if (!validPackId(out.effectId)) {
        out.error = u8"manifest.json 中 effectId 格式不合法";
        return false;
    }
    out.title = root["title"].isString() ? root["title"].asString() : "";
    if (out.title.empty() || out.title.size() > 64) {
        out.error = u8"manifest.json 缺少合法的 title 字段";
        return false;
    }
    out.tokenName = root["tokenName"].isString() && !root["tokenName"].asString().empty()
        ? root["tokenName"].asString()
        : out.title;
    if (out.tokenName.size() > 48) out.tokenName.resize(48);
    out.subtitle = root["subtitle"].isString() ? root["subtitle"].asString() : "";
    if (out.subtitle.size() > 128) out.subtitle.resize(128);
    out.badge = root["badge"].isString() ? root["badge"].asString() : u8"全新上新";
    if (out.badge.size() > 32) out.badge.resize(32);
    out.category = root["category"].isString() ? root["category"].asString() : "epic";
    if (out.category != "epic" && out.category != "funny") out.category = "epic";
    out.scene = root["scene"].isString() ? root["scene"].asString() : "";
    if (out.scene.size() > 128) out.scene.resize(128);
    out.emoji = root["emoji"].isString() && !root["emoji"].asString().empty()
        ? root["emoji"].asString()
        : u8"✨";
    if (out.emoji.size() > 16) out.emoji.resize(16);

    out.version = root["version"].isInt()
        ? (std::max)(1, (std::min)(root["version"].asInt(), 999999))
        : 1;
    out.price = root["price"].isInt()
        ? (std::max)(1, (std::min)(root["price"].asInt(), 1000000))
        : 128;
    out.sortOrder = root["sortOrder"].isInt()
        ? (std::max)(0, (std::min)(root["sortOrder"].asInt(), 100000))
        : 100;

    OpenSslEncryptUtil hasher;
    std::vector<std::string> relCandidates;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(packDir, ec)) {
        if (ec) break;
        const auto fname = entry.path().filename().string();
        if (entry.is_regular_file(ec)) {
            if (validRelFile(fname)) relCandidates.push_back(fname);
        } else if (entry.is_directory(ec) && (fname == "sprites" || fname == "particles")) {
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

    Json::Value filesArr(Json::arrayValue);
    Json::Value particlesArr(Json::arrayValue);
    std::string digestInput = "manifest:" + hasher.sha256Encrypt(rawManifest) + "\n";

    auto hasFile = [&](const std::string& rel) {
        for (const auto& pf : out.files) if (pf.path == rel) return true;
        return false;
    };

    for (const auto& rel : relCandidates) {
        std::string bytes;
        if (!theme_packs::readBinaryFile(packDir / rel, kMaxAssetBytes, bytes)) continue;
        theme_packs::PackFile pf;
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

        if (rel.rfind("particles/", 0) == 0 || rel.rfind("sprites/", 0) == 0) {
            particlesArr.append(rel);
            ++out.particleCount;
        }
        out.files.push_back(std::move(pf));
    }

    out.packHash = hasher.sha256Encrypt(digestInput).substr(0, 16);

    auto resolveNamed = [&](const char* key, const char* prefix) -> std::string {
        if (root[key].isString()) {
            const auto req = root[key].asString();
            if (hasFile(req)) return req;
        }
        for (const auto& pf : out.files) {
            if (pf.path.rfind(prefix, 0) == 0) return pf.path;
        }
        return {};
    };
    out.thumbRel = resolveNamed("thumb", "thumb.");
    out.heroRel = resolveNamed("hero", "hero.");
    out.animRel = resolveNamed("animation", "anim.");
    if (out.thumbRel.empty()) out.thumbRel = !out.heroRel.empty() ? out.heroRel : out.animRel;

    Json::Value cfg(Json::objectValue);
    cfg["tokenName"] = out.tokenName;
    cfg["emoji"] = out.emoji;
    cfg["scene"] = out.scene;
    cfg["primaryColor"] = root["primaryColor"].isString() ? root["primaryColor"].asString() : "#F59E0B";
    cfg["secondaryColor"] = root["secondaryColor"].isString() ? root["secondaryColor"].asString() : "#10B981";
    const int durMs = root["durationMs"].isInt()
        ? (std::max)(1200, (std::min)(root["durationMs"].asInt(), 6000))
        : 3100;
    cfg["durationMs"] = durMs;
    if (root["shakeMarks"].isArray()) {
        Json::Value sm(Json::arrayValue);
        for (const auto& m : root["shakeMarks"]) {
            if (m.isNumeric()) {
                const double v = m.asDouble();
                if (v >= 0.0 && v <= 1.0 && sm.size() < 12) sm.append(v);
            }
        }
        if (!sm.empty()) cfg["shakeMarks"] = sm;
    }
    if (root["fx"].isObject()) {
        cfg["fx"] = root["fx"];
    } else {
        Json::Value fx(Json::objectValue);
        fx["mode"] = !out.animRel.empty() ? "animatedWebp"
            : (!out.heroRel.empty() ? "heroWave" : "rainBounce");
        cfg["fx"] = fx;
    }

    Json::Value packMeta(Json::objectValue);
    packMeta["id"] = out.packId;
    packMeta["version"] = out.version;
    packMeta["hash"] = out.packHash;
    if (!out.thumbRel.empty()) packMeta["thumb"] = out.thumbRel;
    if (!out.heroRel.empty()) packMeta["hero"] = out.heroRel;
    if (!out.animRel.empty()) packMeta["animation"] = out.animRel;
    if (!particlesArr.empty()) packMeta["particles"] = particlesArr;
    packMeta["files"] = filesArr;
    cfg["pack"] = packMeta;
    out.configObj = std::move(cfg);
    return true;
}

inline std::vector<ScannedEffectPack> scanAll(
    const std::vector<points::StarEffectCatalogModel>& existing) {
    struct ExistingInfo {
        int version = 0;
        std::string hash;
    };
    std::map<std::string, ExistingInfo> byEffectId;
    Json::CharReaderBuilder rb;
    for (const auto& ef : existing) {
        ExistingInfo info;
        Json::Value cfg;
        std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
        std::string err;
        if (!ef.configJson.empty() &&
            reader->parse(ef.configJson.data(), ef.configJson.data() + ef.configJson.size(), &cfg, &err) &&
            cfg.isObject() && cfg["pack"].isObject()) {
            const auto& p = cfg["pack"];
            info.version = p["version"].isInt() ? p["version"].asInt() : 0;
            info.hash = p["hash"].isString() ? p["hash"].asString() : "";
        }
        byEffectId[ef.effectId] = info;
    }

    std::vector<ScannedEffectPack> out;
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
        ScannedEffectPack sp;
        if (loadOnePack(packId, sp)) {
            auto it = byEffectId.find(sp.effectId);
            if (it != byEffectId.end()) {
                sp.syncState = (it->second.hash == sp.packHash && it->second.version == sp.version)
                    ? "synced"
                    : "updateAvailable";
            } else {
                sp.syncState = "new";
            }
        }
        out.push_back(std::move(sp));
    }
    return out;
}

inline Json::Value toJson(const ScannedEffectPack& sp) {
    Json::Value v(Json::objectValue);
    v["packId"] = sp.packId;
    v["effectId"] = sp.effectId;
    v["version"] = sp.version;
    v["title"] = sp.title;
    v["tokenName"] = sp.tokenName;
    v["subtitle"] = sp.subtitle;
    v["badge"] = sp.badge;
    v["category"] = sp.category;
    v["scene"] = sp.scene;
    v["emoji"] = sp.emoji;
    v["price"] = sp.price;
    v["sortOrder"] = sp.sortOrder;
    v["thumbRel"] = sp.thumbRel;
    v["heroRel"] = sp.heroRel;
    v["animRel"] = sp.animRel;
    v["packHash"] = sp.packHash;
    v["syncState"] = sp.syncState;
    v["error"] = sp.error;
    v["totalBytes"] = Json::UInt64(sp.totalBytes);
    v["fileCount"] = static_cast<int>(sp.files.size());
    v["particleCount"] = sp.particleCount;
    v["config"] = sp.configObj;
    return v;
}

} // namespace effect_packs
