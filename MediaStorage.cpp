#include "NodePlan.h"
#include "MediaStorage.h"
#include "LargeTransfer.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <fstream>
#include <json/json.h>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#include <sddl.h>
#pragma comment(lib, "advapi32.lib")
#endif

namespace media {
const char fullMessage[] = u8"服务器空间不足发送失败";
namespace {
namespace fs = std::filesystem;
using namespace std;
using Clock = chrono::steady_clock;
string token() {
    random_device rd;
    string s;
    for (int n = 0; n < 32; ++n)
        s += "0123456789abcdef"[rd() & 15];
    return s;
}
bool ordinary(const Path &p) {
#ifdef _WIN32
    auto a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    error_code ec;
    return !fs::is_symlink(fs::symlink_status(p, ec)) && !ec;
#endif
}
bool directory(const Path &p) {
    error_code ec;
    return ordinary(p) && fs::is_directory(p, ec);
}
bool newRoot(const Path &p) {
#ifdef _WIN32
    // Don't inherit the drive root's generic Users read permission.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;OW)", SDDL_REVISION_1, &sd, nullptr))
        return false;
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES), sd, FALSE};
    const bool ok = CreateDirectoryW(p.c_str(), &attrs) != 0;
    LocalFree(sd);
    return ok;
#else
    error_code ec;
    return fs::create_directory(p, ec);
#endif
}
bool valid(const Path &p) {
    auto it = p.begin();
    if (it == p.end() || (*it != "imageData" && *it != "videoData" && *it != "audioData" &&
                          *it != "fileData" && *it != "driveData" && *it != "planData" && *it != "groupResourceData"))
        return false;
    int count = 0;
    for (; it != p.end(); ++it) {
        const auto s = it->string();
        if (s.empty() || (s.size() >= 4 && s[0]=='.' && (s[1]=='q'||s[1]=='Q') &&
                          (s[2]=='x'||s[2]=='X') && s[3]=='-') || s.back() == '.' || s.back() == ' ' ||
            s.find_first_of("/\\:") != string::npos || s.find('\0') != string::npos)
            return false;
        if (s.size() > 180 || s.find_first_of("<>\"|?*") != string::npos ||
            any_of(s.begin(), s.end(), [](unsigned char ch) { return ch < 32; }))
            return false;
        auto stem = s.substr(0, s.find('.'));
        while (!stem.empty() && stem.back() == ' ')
            stem.pop_back();
        transform(stem.begin(), stem.end(), stem.begin(),
                  [](unsigned char c) { return static_cast<char>(toupper(c)); });
        if (stem == "CON" || stem == "NUL" || stem == "PRN" || stem == "AUX" ||
            (stem.size() == 4 && (stem.substr(0, 3) == "COM" || stem.substr(0, 3) == "LPT") &&
             isdigit(static_cast<unsigned char>(stem[3]))))
            return false;
        ++count;
    }
    return count == 3;
}
Bytes freeBytes(const Path &p) {
    error_code ec;
    auto s = fs::space(p, ec);
    return ec || s.available == static_cast<Bytes>(-1) ? 0 : s.available;
}
#ifdef _WIN32
string volume(const Path &path) {
    wchar_t root[MAX_PATH]{}, name[MAX_PATH]{};
    if (!GetVolumePathNameW(path.c_str(), root, MAX_PATH) ||
        !GetVolumeNameForVolumeMountPointW(root, name, MAX_PATH))
        return {};
    return Path(name).string();
}
#endif
vector<Disk> discover() {
    vector<Disk> result;
#ifdef _WIN32
    // A card reader without media must never open a modal dialog on the server.
    struct QuietScan {
        DWORD previous = 0;
        bool applied = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &previous) != 0;
        ~QuietScan() {
            if (applied)
                SetThreadErrorMode(previous, nullptr);
        }
    } quiet;
    const auto primary = volume(fs::current_path());
    if (primary.empty())
        return result;
    const DWORD mask = GetLogicalDrives();
    wchar_t setting[27]{};
    const auto length = GetEnvironmentVariableW(L"BIGCHAT_MEDIA_DRIVES", setting, 27);
    const bool automatic = length == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND;
    const wstring allowed = length > 0 && length < 27 ? setting : L"";
    const bool validList = allowed.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZ") == wstring::npos;
    set<string> seen{primary};
    for (char c = 'A'; c <= 'Z'; ++c) {
        if (!(mask & (1UL << (c - 'A'))))
            continue;
        const string label = string(1, c) + ":";
        const Path root(label + "\\");
        const auto type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
            continue;
        const auto id = volume(root);
        if (id.empty() || !seen.insert(id).second)
            continue;
        DWORD flags = 0;
        if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0))
            continue;
        const bool enabled = automatic ? type == DRIVE_FIXED
                                       : validList && allowed.find(c) != wstring::npos;
        result.push_back(
            {id, label, root,
             enabled && !(flags & FILE_READ_ONLY_VOLUME) && (flags & FILE_PERSISTENT_ACLS) != 0});
    }
#endif
    return result;
}
bool matches(const Disk &disk) {
#ifdef _WIN32
    if (disk.id != "local" && volume(disk.root) != disk.id)
        return false;
#endif
    return directory(disk.root);
}
bool writeAll(const Path &path, string_view data) {
    ofstream out(path, ios::binary | ios::trunc);
    if (!out)
        return false;
    out.write(data.data(), static_cast<streamsize>(data.size()));
    out.close();
    error_code ec;
    return out && fs::file_size(path, ec) == data.size() && !ec;
}
bool probe(const Path &root) {
    const Path path = root / (".qx-probe-" + token());
    error_code ec;
    const bool ok = writeAll(path, "ok");
    return fs::remove(path, ec) && ok;
}
} // namespace

// A volume is enrolled only after a real write probe. The manifest stores
// volume GUIDs and server-created folder names, never arbitrary paths.
struct Storage::Impl {
    // A long verification must not stall another upload by the same user.
    // Only admission and expiry need the account lock for the staging quota.
    std::array<std::mutex,257> uploads, admissions;
    Path file;
    Disk home;
    Scan scan;
    Space space;
    mutex guard;
    map<string, string> folders;
    map<string, Bytes> pending;
    map<string, Clock::time_point> cooldown;
    vector<Disk> roots;
    deque<Event> events;
    string current = "local", label;
    bool full = false, dirty = false, broken = false;
    Disk spool;
    Status view;
    Impl(Path base, Scan detect, Space available)
        : file(base / "config" / "media-volumes.json"),
          home{"local", base.root_name().empty() ? "local" : base.root_name().string(), base},
          scan(std::move(detect)), space(std::move(available)), label(home.label), spool(home) {
        roots.push_back(home);
        try {
            if (!fs::exists(file))
                return;
            ifstream in(file);
            Json::Value v;
            if (!(in >> v) || v["version"] != 1 || !v["folders"].isObject() ||
                !v["pending"].isArray() || !v["full"].isBool())
                throw runtime_error("invalid manifest");
            for (const auto &id : v["folders"].getMemberNames()) {
                const auto name = v["folders"][id].asString();
                if (id.empty() || id == "local" || name.size() != 32 ||
                    name.find_first_not_of("0123456789abcdef") != string::npos)
                    throw runtime_error("invalid volume");
                folders[id] = name;
            }
            current = v["active"].asString();
            if (current != "local" && !folders.count(current))
                throw runtime_error("unknown active");
            label = current == "local" ? home.label : v["label"].asString();
            full = v["full"].asBool();
            for (const auto &e : v["pending"]) {
                const auto kind = e["kind"].asString();
                if (kind != "mediaFull" && kind != "mediaSwitch" && kind != "mediaReady")
                    throw runtime_error("invalid event");
                events.push_back({kind, e["reason"].asString(), e["time"].asInt64()});
            }
        } catch (...) {
            broken = true;
            full = false;
        }
    }
    bool spoolReady(Bytes size) {
        constexpr Bytes margin = 512ULL * 1024 * 1024;
        if (!matches(spool))
            return false;
        auto available = space(spool.root);
        return available >= margin && available - margin >= size;
    }
    bool flush() {
        if (broken)
            return false;
        if (!dirty)
            return true;
        try {
            Json::Value v;
            v["version"] = 1;
            v["active"] = current;
            v["label"] = label;
            v["full"] = full;
            v["folders"] = Json::Value(Json::objectValue);
            for (const auto &f : folders)
                v["folders"][f.first] = f.second;
            v["pending"] = Json::Value(Json::arrayValue);
            for (const auto &e : events) {
                Json::Value row;
                row["kind"] = e.kind;
                row["reason"] = e.reason;
                row["time"] = Json::Int64(e.time);
                v["pending"].append(row);
            }
            fs::create_directories(file.parent_path());
            Path tmp = file;
            tmp += ".tmp";
            if (!writeAll(tmp, Json::writeString(Json::StreamWriterBuilder(), v)))
                return false;
#ifdef _WIN32
            if (!MoveFileExW(tmp.c_str(), file.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return false;
#else
            fs::rename(tmp, file);
#endif
            dirty = false;
            return true;
        } catch (...) {
            return false;
        }
    }
    void event(string kind, string reason) {
        const auto now = chrono::system_clock::now().time_since_epoch();
        events.push_back({std::move(kind), std::move(reason),
                          chrono::duration_cast<chrono::milliseconds>(now).count()});
        dirty = true;
    }
    Bytes usable(const Disk &disk) {
        auto bytes = space(disk.root);
        const auto held = pending[disk.id];
        return bytes > held ? bytes - held : 0;
    }
    bool fits(const Disk &disk, Bytes size) {
        if (!disk.writable || cooldown[disk.id] > Clock::now() || !matches(disk))
            return false;
        const auto n = usable(disk);
        return n >= reserve && n - reserve >= size;
    }
    vector<Disk> refresh() {
        roots = {home};
        vector<Disk> fresh;
        for (auto disk : scan()) {
            auto it = folders.find(disk.id);
            if (it == folders.end()) {
                // A new physical disk has no matching mount on the core yet.
                if (!cluster::plan.splitMedia()) fresh.push_back(disk);
                continue;
            }
            disk.root /= "BigChatMedia-" + it->second;
            if (matches(disk))
                roots.push_back(disk);
        }
        view.missing = static_cast<unsigned>(folders.size() + 1 - roots.size());
        return fresh;
    }
    void unavailable() {
        if (!full)
            event("mediaFull", broken ? u8"媒体卷配置异常，暂停写入，请检查 config/media-volumes.json"
                                      : u8"没有可保留 10 GiB 的可写媒体盘，请检查空间、挂载和权限");
        full = true;
        view.blocked = true;
        view.available = 0;
        view.active = label;
        flush();
    }
    // All calls under guard. Never hold the lock while copying media or
    // delivering events. Keep using the selected volume until it fills.
    Disk choose(Bytes size, bool verify) {
        if (broken) {
            unavailable();
            return {};
        }
        if (!verify && !full) {
            for (const auto &disk : roots)
                if (disk.id == current && fits(disk, size))
                    return disk;
        }
        auto fresh = refresh();
        vector<Disk> candidates = roots;
        candidates.insert(candidates.end(), fresh.begin(), fresh.end());
        stable_partition(candidates.begin(), candidates.end(),
                         [&](const Disk &d) { return d.id == current; });
        for (auto disk : candidates) {
            if (!fits(disk, size))
                continue;
            const bool enroll = disk.id != "local" && !folders.count(disk.id);
            string name;
            if (enroll) {
                name = token();
                disk.root /= "BigChatMedia-" + name;
                if (!newRoot(disk.root))
                    continue;
            }
            if ((verify || enroll || full || disk.id != current) && !probe(disk.root)) {
                if (enroll) {
                    error_code ec;
                    fs::remove(disk.root, ec);
                }
                cooldown[disk.id] = Clock::now() + chrono::seconds(15);
                continue;
            }
            if (enroll) {
                folders[disk.id] = name;
                dirty = true;
                if (!flush()) {
                    folders.erase(disk.id);
                    error_code ec;
                    fs::remove(disk.root, ec);
                    continue;
                }
                roots.push_back(disk);
            }
            if (current != disk.id) {
                event("mediaSwitch",
                      u8"媒体写入盘由 " + label + u8" 切换到 " + disk.label + u8"，历史文件保留在原盘");
            }
            if (full)
                event("mediaReady", disk.label + u8" 媒体写入已恢复");
            if (label != disk.label)
                dirty = true;
            current = disk.id;
            label = disk.label;
            full = false;
            view.active = label;
            view.blocked = false;
            view.available = usable(disk);
            flush();
            return disk;
        }
        if (size <= 1)
            unavailable();
        else {
            // A large request can fail while small files still fit.
            bool any = false;
            for (const auto &disk : roots)
                if (fits(disk, 1)) {
                    any = true;
                    break;
                }
            if (!any)
                unavailable();
        }
        return {};
    }
    static Path lookup(const vector<Disk> &volumes, const Path &relative) {
        Path result;
        for (const auto &d : volumes) {
            const auto path = d.root / relative;
            error_code ec;
            if (!fs::is_regular_file(path, ec))
                continue;
            if (!result.empty() || !matches(d) || !ordinary(path) || !directory(path.parent_path()) ||
                !directory(path.parent_path().parent_path()))
                throw runtime_error("ambiguous media path");
            result = path;
        }
        return result;
    }
};

Storage::Storage(Path base, Scan scan, Space space)
    : impl(new Impl(fs::absolute(base).lexically_normal(), std::move(scan), std::move(space))) {}
Storage::~Storage() = default;
Storage &storage() {
    static Storage instance(fs::current_path(), discover, freeBytes);
    return instance;
}
Path Storage::start() {
    lock_guard<mutex> lock(impl->guard);
    if (!cluster::plan.core && impl->folders.size()+1 != cluster::plan.mounts.size())
        throw runtime_error("Configure one media mount per volume, including the working directory");
    auto d = impl->choose(1, true);
    // Prefer stable local staging so unplugging an external media volume
    // does not strand Drogon's temporary directory on an absent disk.
    if (!d.id.empty() && !impl->spoolReady(302ULL * 1024 * 1024))
        impl->spool = d;
    impl->view.spoolLow = !impl->spoolReady(302ULL * 1024 * 1024);
    return impl->spool.root;
}
Status Storage::status() {
    lock_guard<mutex> lock(impl->guard);
    return impl->view;
}
bool Storage::canReceive(Bytes size) {
    lock_guard<mutex> lock(impl->guard);
    // Drogon's temporary body directory is fixed for this process lifetime.
    if (size >= 1024 * 1024 && !impl->spoolReady(size)) {
        impl->view.spoolLow = true;
        return false;
    }
    if (impl->broken)
        return false;
    for (const auto &disk : impl->roots)
        if (impl->fits(disk, size))
            return true;
    // Probes are advisory. An uncommitted size hint must never cause
    // registration or a cutover. The upload makes the authoritative choice.
    auto fresh = impl->refresh();
    for (const auto &disk : impl->roots)
        if (impl->fits(disk, size))
            return true;
    for (const auto &disk : fresh)
        if (impl->fits(disk, size))
            return true;
    return false;
}
Path Storage::find(const Path &relative) {
    for (const auto &segment : relative)
        if (segment == "..")
            return {};
    if (!valid(relative.lexically_normal()))
        return {};
    // Only the primary performs timed privacy and moment deletions. Never
    // fall back to stale local copies when a remote share disappears.
    const auto clean = relative.lexically_normal();
    if (cluster::plan.core && !cluster::plan.media && *clean.begin() != "planData") {
        vector<Disk> mounts;
        for (const auto& root : cluster::plan.mounts) {
            if (!directory(root)) return {};
            mounts.push_back({"local","shared",root,false});
        }
        try { return Impl::lookup(mounts, clean); } catch (...) { return {}; }
    }
    vector<Disk> snapshot;
    {
        lock_guard<mutex> lock(impl->guard);
        snapshot = impl->roots;
    }
    try {
        return Impl::lookup(snapshot, relative.lexically_normal());
    } catch (...) {
        return {};
    }
}
void Storage::monitor(const function<void(const Event &)> &deliver) {
    unique_lock<mutex> lock(impl->guard);
    impl->choose(1, true);
    impl->view.spoolLow = !impl->spoolReady(302ULL * 1024 * 1024);
    while (!impl->events.empty()) {
        auto e = impl->events.front();
        lock.unlock();
        deliver(e); // Failed delivery leaves the event queued for retry.
        lock.lock();
        impl->events.pop_front();
        impl->dirty = true;
        impl->flush();
    }
}

Result Storage::save(const vector<Part> &parts, const Protect &protect) {
    Bytes size = 0;
    if (parts.empty())
        return {Outcome::failed, {}};
    for (const auto &part : parts) {
        if (!valid(part.relative) || part.data.empty() || part.data.size() > 300ULL * 1024 * 1024)
            return {Outcome::failed, {}};
        size += part.data.size();
    }
    // Separate staging names and a final, locked collision check prevent
    // simultaneous uploads from publishing partial or mismatched files.
    for (int attempt = 0; attempt < 27; ++attempt) {
        vector<Path> temps, targets;
        Disk disk;
        try {
            lock_guard<mutex> lock(impl->guard);
            disk = impl->choose(size, false);
            if (disk.id.empty())
                return {Outcome::full, {}};
            for (const auto &part : parts) {
                if (!Impl::lookup(impl->roots, part.relative).empty())
                    return {Outcome::conflict, {}};
                auto dest = disk.root / part.relative;
#ifdef _WIN32
                // Reject an overlong request without quarantining healthy drives.
                if (dest.native().size() >= MAX_PATH)
                    return {Outcome::failed, {}};
#endif
                targets.push_back(dest);
                temps.push_back(dest.parent_path() / (".qx-" + token() + ".uploading"));
            }
            impl->pending[disk.id] += size;
        } catch (...) {
            return {Outcome::failed, {}};
        }
        size_t published = 0, created = 0;
        bool conflict = false;
        try {
            for (size_t i = 0; i < parts.size(); ++i) {
                auto folder = temps[i].parent_path();
                for (const auto &dir : {folder.parent_path(), folder}) {
                    fs::create_directory(dir);
                    if (!directory(dir))
                        throw runtime_error("invalid media directory");
                }
                ++created;
                if (!writeAll(temps[i], parts[i].data) || (protect && !protect(temps[i])))
                    throw runtime_error("write failed");
            }
            lock_guard<mutex> lock(impl->guard);
            if (!matches(disk) || impl->space(disk.root) < reserve)
                throw runtime_error("volume offline or reserve consumed");
            for (size_t i = 0; i < parts.size(); ++i) {
                if (!Impl::lookup(impl->roots, parts[i].relative).empty() || fs::exists(targets[i])) {
                    conflict = true;
                    throw runtime_error("duplicate media");
                }
                fs::rename(temps[i], targets[i]);
                ++published;
            }
            impl->pending[disk.id] -= size;
            return {Outcome::saved, std::move(targets)};
        } catch (...) {
            error_code ec;
            if (matches(disk)) {
                for (size_t i = 0; i < created; ++i)
                    fs::remove(i < published ? targets[i] : temps[i], ec);
            }
            lock_guard<mutex> lock(impl->guard);
            impl->pending[disk.id] -= size;
            if (conflict)
                return {Outcome::conflict, {}};
            impl->cooldown[disk.id] = Clock::now() + chrono::seconds(30);
        }
    }
    return {Outcome::full, {}};
}
namespace {
Path stampPath(const Path& p) {
    return p.parent_path()/(".qx-"+transfer::hash(p.filename().string())+".sha");
}
string stamp(const Path& p) {
    return to_string(fs::file_size(p))+" "+to_string(static_cast<long long>(fs::last_write_time(p).time_since_epoch().count()));
}
bool regular(const Path& path) {
    error_code ec;
    return ordinary(path) && fs::is_regular_file(path,ec);
}
size_t stripe(const string& owner) {
    return hash<string>{}(owner)%257;
}
}
void discardDigest(const Path& p) noexcept {
    try {
        error_code ec;
        if (!fs::exists(p,ec) && !ec) fs::remove(stampPath(p),ec);
    } catch (...) {
        // No published file depends on this validator.
    }
}
string verifiedDigest(const Path& p) {
    const auto path=stampPath(p);
    if (!regular(path)) return {};
    ifstream in(path,ios::binary);
    string digest, version;
    if (!getline(in,digest) || !getline(in,version) || !transfer::digestValid(digest) || version!=stamp(p))
        return {};
    return digest;
}

Receipt Storage::transfer(const Upload& u) {
    using Action=Upload::Action;
    if (!valid(u.relative) || !transfer::digestValid(u.accountKey) || !transfer::digestValid(u.digest) ||
        !u.total || u.total>(*u.relative.begin()=="driveData"?5ULL*1024*1024*1024+(u.sealed?3*1024*1024:0):transfer::limit) || u.offset>u.total ||
        (u.action==Action::append && (u.data.empty() || u.data.size()>transfer::chunk+(u.sealed?1024:0) ||
                                     u.data.size()>u.total-u.offset))) return {400};
    unique_lock<mutex> admission(impl->admissions[stripe(u.accountKey)],defer_lock);
    if (u.action==Action::append && u.offset==0 && !admission.try_lock()) return {429};
    unique_lock<mutex> writer(impl->uploads[stripe(u.accountKey+u.digest)],try_to_lock);
    if (!writer) return {429};
    // The resume identity deliberately excludes the message id. Picking the
    // same source again can recover the bytes without reusing a chat message.
    const string leaf=u.digest+".part";
    const Path folder=Path(".qx-transfers")/u.accountKey;
    Disk disk;
    Path temp, dest;
    Bytes offset=0;
    size_t count=0;
    vector<Disk> snapshot;
    {
        lock_guard<mutex> lock(impl->guard);
        if (impl->broken) return {503};
        snapshot=impl->roots;
    }
    const auto published=Impl::lookup(snapshot,u.relative);
    if (!published.empty()) {
        if (fs::file_size(published)==u.total && verifiedDigest(published)==u.digest)
            return {100,u.total,published};
        return {409};
    }
    for (const auto& d:snapshot) {
        auto dir=d.root/folder;
        if (!matches(d) || !directory(dir.parent_path()) || !directory(dir)) continue;
        auto p=dir/leaf;
        if (regular(p)) {
            if (!temp.empty()) return {409};
            temp=p;
            disk=d;
            offset=fs::file_size(p);
        }
        if (u.action==Action::append && !u.offset) {
            for (auto& entry:fs::directory_iterator(dir))
                if (entry.path().extension()==".part") ++count;
        }
    }
    if (u.action==Action::cancel) {
        if (!temp.empty()) {
            if (!disk.writable || !matches(disk)) return {503};
            fs::remove(temp);
        }
        return {100};
    }
    if (offset>u.total) return {409};
    if (u.action==Action::status) {
        // No multipart spool is needed for these small chunks.
        if (offset==u.total) return {100,offset};
        lock_guard<mutex> lock(impl->guard);
        if (!temp.empty() && impl->fits(disk,u.total-offset)) return {100,offset};
        auto enough=[&](const Disk& d) { return impl->fits(d,u.total); };
        if (none_of(impl->roots.begin(),impl->roots.end(),enough)) {
            const auto fresh=impl->refresh();
            if (none_of(impl->roots.begin(),impl->roots.end(),enough) &&
                none_of(fresh.begin(),fresh.end(),enough)) return {507};
        }
        // Restart on a different volume only when the prefix cannot grow
        // here and another volume has enough room for the entire file.
        if (!temp.empty()) {
            if (!matches(disk) || !disk.writable || !fs::remove(temp)) return {507};
        }
        return {100,0};
    }
    if (u.action==Action::finish && offset!=u.total) return {409,offset};
    if (u.action==Action::append) {
        if (offset!=u.offset) {
            // A retry after an acknowledgement was lost is idempotent.
            if (offset==u.offset+u.data.size()) {
                if(u.retry)return {u.retry(temp)?100:409,offset};
                ifstream in(temp,ios::binary);
                in.seekg(static_cast<streamoff>(u.offset));
                string prior(u.data.size(),char{});
                if (in.read(prior.data(),static_cast<streamsize>(prior.size())) && prior==u.data)
                    return {100,offset};
            }
            return {409,offset};
        }
        if (temp.empty() && count>=4) return {429};
        {
            lock_guard<mutex> lock(impl->guard);
            if (temp.empty()) {
                disk=impl->choose(u.total,false);
                if (disk.id.empty()) return {507};
                temp=disk.root/folder/leaf;
            }
#ifdef _WIN32
            if ((disk.root/u.relative).native().size()>=MAX_PATH || temp.native().size()>=MAX_PATH)
                return {400};
#endif
            if (!impl->fits(disk,u.data.size())) return {507};
            impl->pending[disk.id]+=u.data.size();
        }
        bool ok=false;
        try {
            for (const auto& dir:{temp.parent_path().parent_path(),temp.parent_path()}) {
                fs::create_directory(dir);
                if (!directory(dir)) throw runtime_error("invalid staging path");
            }
            if (!matches(disk) || (fs::exists(temp) && (!regular(temp) || fs::file_size(temp)!=offset)))
                throw runtime_error("staging conflict");
            ofstream out(temp,ios::binary|ios::app);
            out.write(u.data.data(),static_cast<streamsize>(u.data.size()));
            out.close();
            ok=out && fs::file_size(temp)==offset+u.data.size();
        } catch (...) { ok=false; }
        {
            lock_guard<mutex> lock(impl->guard);
            impl->pending[disk.id]-=u.data.size();
            ok=ok && matches(disk) && impl->space(disk.root)>=reserve;
        }
        if (!ok) {
            error_code ec;
            if (matches(disk) && regular(temp)) fs::resize_file(temp,offset,ec);
            return {507,offset};
        }
        return {100,offset+u.data.size()};
    }

    if (!disk.writable || !matches(disk)) return {507};
    if (u.video) {
        char header[12];
        ifstream input(temp,ios::binary);
        if (!input.read(header,sizeof(header)) || string_view(header+4,4)!="ftyp") {
            fs::remove(temp);
            return {415};
        }
    }
    if (u.verify ? !u.verify(temp) : transfer::fileHash(temp)!=u.digest) {
        fs::remove(temp);
        return {422};
    }
    dest=disk.root/u.relative;
    for (const auto& dir:{dest.parent_path().parent_path(),dest.parent_path()}) {
        fs::create_directory(dir);
        if (!directory(dir)) return {500};
    }
    lock_guard<mutex> lock(impl->guard);
    if (!matches(disk) || impl->space(disk.root)<reserve) return {507};
    if (!Impl::lookup(impl->roots,u.relative).empty() || fs::exists(dest)) return {409};
    // Write the validator first. The same-volume rename is the visibility point.
    auto metadata=stampPath(dest);
    if (fs::exists(metadata) && !regular(metadata)) return {500};
    if (!writeAll(metadata,u.digest+"\n"+stamp(temp)+"\n")) return {507};
    fs::rename(temp,dest);
    return {100,u.total,dest};
}

void Storage::expireTransfers() {
    vector<Disk> snapshot;
    {
        lock_guard<mutex> lock(impl->guard);
        snapshot=impl->roots;
    }
    const auto cutoff=fs::file_time_type::clock::now()-chrono::hours(24);
    for (auto& d:snapshot) {
        const auto root=d.root/".qx-transfers";
        if (!d.writable || !matches(d) || !directory(root)) continue;
        for (const auto& folder:fs::directory_iterator(root)) {
            const auto key=folder.path().filename().string();
            if (!transfer::digestValid(key) || !directory(folder.path())) continue;
            unique_lock<mutex> admission(impl->admissions[stripe(key)],try_to_lock);
            if (!admission) continue;
            error_code ec;
            for (const auto& part:fs::directory_iterator(folder)) {
                auto p=part.path();
                const auto digest=p.stem().string();
                if (p.extension()!=".part" || !transfer::digestValid(digest)) continue;
                unique_lock<mutex> writer(impl->uploads[stripe(key+digest)],try_to_lock);
                if (writer && regular(p) && fs::last_write_time(p)<cutoff) fs::remove(p,ec);
            }
            fs::remove(folder.path(),ec); // succeeds only if empty
        }
    }
}
} // namespace media
