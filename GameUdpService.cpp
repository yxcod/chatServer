#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/select.h>
#include <unistd.h>
#endif
#include "GameUdpService.h"
#include "GameRoomService.h"
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <system_error>
#include <cstdint>
#include <unordered_map>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
#ifdef _WIN32
using Socket = SOCKET;
using Length = int;
constexpr Socket invalid = INVALID_SOCKET;
#else
using Socket = int;
using Length = socklen_t;
constexpr Socket invalid = -1;
#endif

int configuredPort() {
#ifdef _MSC_VER
    char* raw = nullptr;
    size_t size = 0;
    if (_dupenv_s(&raw, &size, "CHATSERVER_GAME_UDP_PORT")) return 0;
    std::string value = raw ? raw : "5556";
    std::free(raw);
#else
    const auto raw = std::getenv("CHATSERVER_GAME_UDP_PORT");
    std::string value = raw ? raw : "5556";
#endif
    if (value.empty() || value.size()>5 || value.find_first_not_of("0123456789")!=std::string::npos) return 0;
    const int n = std::atoi(value.c_str());
    return n >= 1024 && n <= 65535 ? n : 0;
}

std::string mac(const std::string& key, const std::string& data) {
    unsigned char tag[32];
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char*>(data.data()), data.size(), tag, nullptr))
        return {};
    return std::string(reinterpret_cast<const char*>(tag), 16);
}

uint32_t word(const char* p) {
    uint32_t n;
    std::memcpy(&n,p,4);
    return ntohl(n);
}
std::string pack(uint32_t n) {
    n = htonl(n);
    return std::string(reinterpret_cast<const char*>(&n),4);
}

struct Session {
    std::string user, room, key, cookie;
    sockaddr_in peer{};
    uint32_t lastProbe = 0, lastInput = 0, sent = 0;
    int count = 0;
    bool receiving = false;
    Clock::time_point since{}, verified{}, checkpoint{}, challenged{};
};

class Service {
    std::mutex mutex;
    std::unordered_map<std::string, Session> sessions;
    std::unordered_map<std::string, std::string> ids;
    Socket fd = invalid;
    int port = 0;
    std::atomic<bool> done{false};
    std::thread worker;
#ifdef _WIN32
    bool winsock = false;
#endif
    void run() {
        while (!done) {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(fd, &readSet);
            timeval timeout{0, 100000};
#ifdef _WIN32
            const int nfds = 0;
#else
            const int nfds = fd+1;
#endif
            if (select(nfds, &readSet, nullptr, nullptr, &timeout) <= 0) continue;
            char data[128];
            sockaddr_in source{};
            Length length = sizeof(source);
            const auto n = recvfrom(fd,data,sizeof(data),0,reinterpret_cast<sockaddr*>(&source),&length);
            if (n == 46 || n == 49 || n == 61 || n == 73) receive(data,static_cast<int>(n),source);
        }
    }
    // id[16] | counter BE32 | typed body | HMAC-SHA256[0:16].
    bool sendPacket(const std::string& id, Session& s, const std::string& body) {
        auto bytes = id + pack(s.sent+1) + body;
        auto tag = mac(s.key,bytes);
        if (tag.empty()) return false;
        bytes += tag;
        const int n = static_cast<int>(bytes.size());
        if (sendto(fd,bytes.data(),n,0,reinterpret_cast<sockaddr*>(&s.peer),sizeof(s.peer)) != n) return false;
        ++s.sent;
        return true;
    }
    void receive(const char* data, int n, const sockaddr_in& from) {
        const std::string id(data,16);
        std::lock_guard<std::mutex> lock(mutex);
        auto entry = sessions.find(id);
        if (entry == sessions.end()) return;
        auto& s = entry->second;
        const auto counter = word(data+16);
        // Input bursts must not invalidate the probe that renews the lease.
        // Independently reject replays per type without allowing late probes
        // from an old NAT endpoint to move the session back.
        const bool probe = n==46 && data[20]=='P';
        if (!probe && !((n==49 || n==61 || n==73) && data[20]=='I')) return;
        const bool same = from.sin_addr.s_addr == s.peer.sin_addr.s_addr &&
                          from.sin_port == s.peer.sin_port;
        if (!same && (!probe || counter <= s.lastInput)) return;
        auto& last = probe ? s.lastProbe : s.lastInput;
        if (counter <= last) return;
        const auto tag = mac(s.key,std::string(data,n-16));
        if (tag.empty() || CRYPTO_memcmp(tag.data(),data+n-16,16)) return;
        const auto now = Clock::now();
        if (now-s.since >= 1s) {s.since=now; s.count=0;}
        if (++s.count > 120) return;
        last = counter;
        if (probe) {
            // Verify return reachability again on every NAT rebind. A single
            // spoofed datagram can never direct snapshots to another host.
            if (!same || now-s.challenged > 3s || s.cookie.empty()) {
                unsigned char nonce[8];
                if (RAND_bytes(nonce,8)!=1) return;
                s.cookie.assign(reinterpret_cast<const char*>(nonce),8);
                s.peer = from;
                if (s.lastInput < counter) s.lastInput = counter;
                s.verified = {};
                s.receiving = false;
            } else if (!CRYPTO_memcmp(s.cookie.data(),data+21,8)) {
                s.verified = now;
                // The last flag confirms actual reception of game frames.
                s.receiving = data[29]!=0;
            }
            s.challenged = now;
            sendPacket(id,s,"A"+pack(counter)+s.cookie);
        } else if (s.verified!=Clock::time_point{} &&
                   now-s.verified < 1200ms) {
            // Only ordered inputs for this seat, never client-supplied room IDs.
            // Authenticate and validate the complete batch before applying
            // any edge. Timeline still requires the next exact seat sequence.
            for (int pos=21; pos<n-16; pos+=12) {
                const auto seq=word(data+pos), at=word(data+pos+4), keys=word(data+pos+8);
                if (!seq || seq>2147483647 || at>2147483647 || keys>1023 ||
                    (keys & 192)==192) return;
                if (pos>21 && (seq!=word(data+pos-12)%2147483647+1 ||
                               at<word(data+pos-8))) return;
            }
            Json::Value q;
            q["roomId"]=s.room;
            for (int pos=21; pos<n-16; pos+=12) {
                q["seq"]=static_cast<int>(word(data+pos));
                q["at"]=static_cast<int>(word(data+pos+4));
                q["keys"]=static_cast<int>(word(data+pos+8));
                arenaInput(s.user,q,true);
            }
        }
    }
    void erase(const std::string& user) {
        auto old = ids.find(user);
        if (old==ids.end()) return;
        sessions.erase(old->second);
        ids.erase(old);
    }
public:
    Service() {
        const int requested = configuredPort();
        if (!requested) return;
#ifdef _WIN32
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2,2),&data)) return;
        winsock = true;
#endif
        fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd==invalid) return;
#ifdef _WIN32
        u_long nonblocking=1;
        if (ioctlsocket(fd,FIONBIO,&nonblocking)) return;
#else
        if (fd>=FD_SETSIZE || fcntl(fd,F_SETFL,O_NONBLOCK)<0) return;
#endif
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<unsigned short>(requested));
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))) return;
        try { worker = std::thread([this]{run();}); port=requested; }
        catch (const std::system_error&) { /* optional path unavailable */ }
    }
    ~Service() {
        done=true;
        if (worker.joinable()) worker.join();
#ifdef _WIN32
        if (fd!=invalid) closesocket(fd);
        if (winsock) WSACleanup();
#else
        if (fd!=invalid) close(fd);
#endif
    }
    int attach(const std::string& user, const std::string& room, const std::string& grant) {
        if (!port || grant.size()<32) return 0;
        const auto id=mac(grant,"game-udp-v1/id/"+room);
        const auto key=mac(grant,"game-udp-v1/key/"+room);
        if (id.empty() || key.empty()) return 0;
        std::lock_guard<std::mutex> lock(mutex);
        erase(user);
        ids[user]=id;
        auto& s = sessions[id];
        s.user=user;
        s.room=room;
        s.key=key;
        return port;
    }
    void revoke(const std::string& user) {
        std::lock_guard<std::mutex> lock(mutex);
        erase(user);
    }
    bool frame(const std::string& user,const std::string& room,const std::string& json) {
        if (!port || json.size()+37>1200) return false;
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = ids.find(user);
        if (it==ids.end()) return false;
        auto& s = sessions.at(it->second);
        const auto now = Clock::now();
        if (s.room!=room || s.verified==Clock::time_point{} || now-s.verified>=1200ms ||
            !sendPacket(it->second,s,"F"+json)) return false;
        if (!s.receiving || now-s.checkpoint>=100ms) { s.checkpoint=now; return false; }
        return true;
    }
};
Service& service() { static Service instance; return instance; }
}
int gameudp::open(const std::string& user,const std::string& room,const std::string& grant) {
    return service().attach(user,room,grant);
}
void gameudp::revoke(const std::string& user) { service().revoke(user); }
bool gameudp::frame(const std::string& user,const std::string& room,const std::string& json) {
    return service().frame(user,room,json);
}
