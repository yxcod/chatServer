#pragma once
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <json/json.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace cluster {
inline constexpr const char* gamePath = "/_bigchat/game-v1";
inline constexpr const char* privatePath = "/_bigchat/private-v1";
inline constexpr const char* mediaPaths[] = {
    "/api/media/capacity", "/api/drive", "/api/drive/download", "/api/transfer",
    "/api/image/download", "/api/image/upload", "/api/file/download", "/api/file/upload",
    "/api/video/download", "/api/video/upload", "/api/audio/download", "/api/audio/upload",
    "/api/audio/transcribe", "/api/group/resource/upload", "/api/group/resource/list",
    "/api/group/resource/download", "/api/group/resource/cover",
    "/api/group/resource/cover/upload", "/api/group/resource/delete"
};
inline std::string env(const char* key) {
#ifdef _MSC_VER
    char* value = nullptr;
    if (_dupenv_s(&value, nullptr, key) != 0 || !value) return {};
    const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
    return owned.get();
#else
    auto p = std::getenv(key);
    return p ? p : "";
#endif
}
inline bool internalIp(const std::string& ip) {
    std::array<unsigned,4> octets{};
    size_t pos = 0;
    for (auto& n : octets) {
        auto start = pos;
        while (pos < ip.size() && ip[pos] >= '0' && ip[pos] <= '9') {
            n = n * 10 + ip[pos++] - '0';
            if (n > 255) return false;
        }
        if (pos == start || (pos-start > 1 && ip[start]=='0')) return false;
        if (&n != &octets.back() && (pos == ip.size() || ip[pos++] != '.')) return false;
    }
    return pos == ip.size() && (ip == "127.0.0.1" || octets[0]==10 ||
        (octets[0]==172 && octets[1]>=16 && octets[1]<=31) ||
        (octets[0]==192 && octets[1]==168));
}
struct Endpoint {
    std::string ip = "0.0.0.0";
    unsigned short port = 5555;
    std::string address() const { return ip + ":" + std::to_string(port); }
};
struct Plan {
    bool core=true, media=true, game=true;
    Endpoint local, primary, files, engine;
    std::string database = "127.0.0.1";
    std::vector<std::filesystem::path> mounts;
    std::string mediaKey, gameKey;
    bool splitMedia() const { return primary.address()!=files.address(); }
    bool splitGame() const { return primary.address()!=engine.address(); }
    bool serves(const std::string& path) const {
        if (path=="/hello") return true;
        if (path.rfind("/_bigchat",0)==0) return false;
        for (auto entry : mediaPaths) if (path==entry) return media;
        return core;
    }
    // Include inside the existing public API route, never on the admin site.
    std::string caddy() const {
        std::string out = "route {\n  respond /_bigchat* 404\n  respond /api/admin/* 404\n";
        if (splitMedia()) {
            out += "  @qxMedia path";
            for (auto path : mediaPaths) out += std::string(" ") + path;
            out += "\n  reverse_proxy @qxMedia " + files.address() + "\n";
        }
        return out + "  reverse_proxy " + primary.address() + "\n}\n";
    }
};
inline Plan plan;

inline void requireConfig(bool valid) {
    if (!valid) throw std::runtime_error("Invalid node topology, role assignment or private endpoint");
}
inline Plan parse(std::istream& stream, const std::string& node) {
    Json::CharReaderBuilder b;
    b["rejectDupKeys"]=true; b["failIfExtra"]=true;
    Json::Value obj;
    std::string errors;
    requireConfig(Json::parseFromStream(b,stream,&obj,&errors) && obj.isObject() &&
                  obj["version"]==1 && obj["nodes"].isObject());
    for (const auto& name : obj.getMemberNames())
        requireConfig(name=="version" || name=="nodes" || name=="core" ||
                      name=="media" || name=="game" || name=="database" || name=="mediaMounts");
    const auto& nodes=obj["nodes"];
    requireConfig(nodes.size()>=1 && nodes.size()<=3);
    auto endpoint = [&](const std::string& id) {
        const auto& n=nodes[id];
        requireConfig(!id.empty() && id.size()<=48 &&
                      id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string::npos &&
                      n.isObject() && n.size()==2 &&
                      n["ip"].isString() && internalIp(n["ip"].asString()) &&
                      n["port"].isUInt() && n["port"].asUInt()>=1024 &&
                      n["port"].asUInt()<=65535 && n["port"].asUInt()!=5556);
        return Endpoint{n["ip"].asString(),static_cast<unsigned short>(n["port"].asUInt())};
    };
    Plan p;
    p.local=endpoint(node);
    requireConfig(obj["core"].isString() && obj["media"].isString() && obj["game"].isString());
    p.primary=endpoint(obj["core"].asString());
    p.files=endpoint(obj["media"].asString());
    p.engine=endpoint(obj["game"].asString());
    p.core=obj["core"]==node; p.media=obj["media"]==node; p.game=obj["game"]==node;
    for (const auto& id : nodes.getMemberNames()) {
        requireConfig(obj["core"]==id || obj["media"]==id || obj["game"]==id);
        for (const auto& other : nodes.getMemberNames())
            requireConfig(id==other || endpoint(id).address()!=endpoint(other).address());
    }
    for (const auto& id:nodes.getMemberNames())
        requireConfig((endpoint(id).ip=="127.0.0.1")==(p.primary.ip=="127.0.0.1"));
    requireConfig(obj["database"].isString() && internalIp(obj["database"].asString()));
    p.database=obj["database"].asString();
    if (p.splitMedia()) {
        requireConfig(p.primary.ip==p.files.ip || p.database!="127.0.0.1");
        const auto& roots=obj["mediaMounts"];
        requireConfig(roots.isArray() && roots.size()>0);
        for (const auto& root : roots) {
            requireConfig(root.isString() && root.asString().find('\0')==std::string::npos);
            auto path=std::filesystem::u8path(root.asString());
            requireConfig(path.is_absolute() && path!=path.root_path());
            for (const auto& segment:path) requireConfig(segment!="..");
            for (const auto& existing:p.mounts) requireConfig(existing!=path);
            p.mounts.push_back(path);
        }
    }
    return p;
}
inline void load() {
    const auto file=env("CHATSERVER_TOPOLOGY"), node=env("CHATSERVER_NODE");
    if (file.empty() && node.empty()) return;
    std::ifstream in(std::filesystem::u8path(file));
    if (!in || node.empty()) throw std::runtime_error("Set both CHATSERVER_TOPOLOGY and CHATSERVER_NODE");
    plan=parse(in,node);
}
inline void prepare() {
    auto key=[](const char* name) {
        auto s=env(name);
        if (s.size()!=64 || s.find_first_not_of("0123456789abcdef")!=std::string::npos)
            throw std::runtime_error(std::string("Missing 32-byte hex secret: ")+name);
        return s;
    };
    if (plan.splitMedia() && (plan.core || plan.media))
        plan.mediaKey=key("CHATSERVER_MEDIA_KEY");
    if (plan.splitGame() && (plan.core || plan.game))
        plan.gameKey=key("CHATSERVER_GAME_KEY");
    if (!plan.mediaKey.empty() && plan.mediaKey==plan.gameKey)
        throw std::runtime_error("Use different game and media secrets");
    if (plan.core && !plan.media)
        for (const auto& root : plan.mounts)
            if (!std::filesystem::is_directory(root))
                throw std::runtime_error("Missing shared media directory");
}
}
