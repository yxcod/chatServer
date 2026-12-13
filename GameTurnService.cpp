#include "GameTurnService.h"
#include "GameRoomService.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <algorithm>
#include <cstdlib>
#include <ctime>

namespace {
std::string setting(const char* name) {
#ifdef _MSC_VER
    char* raw = nullptr;
    size_t size = 0;
    if (_dupenv_s(&raw, &size, name) != 0 || !raw) return {};
    std::string value(raw);
    std::free(raw);
    return value;
#else
    const auto raw = std::getenv(name);
    return raw ? raw : "";
#endif
}

bool validHost(const std::string& host) {
    if (host.empty() || host.size() > 253 || host.back() == '.') return false;
    size_t length = 0;
    char last = 0;
    for (const char c : host) {
        if (c == '.') {
            if (!length || last == '-') return false;
            length = 0;
        } else {
            if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
                !(c >= '0' && c <= '9') && !(c == '-' && length)) return false;
            if (++length > 63) return false;
        }
        last = c;
    }
    return last != '-';
}
}

Json::Value gameTurnConfig(bool secureChat, bool secureStream,
                           const std::string& user, const std::string& roomId) {
    if (!secureChat || !secureStream || roomId.empty() || roomId.size() > 128 ||
        !canUseGameRelay(user, roomId)) return {};
    static const auto host = setting("CHATSERVER_TURN_HOST");
    static const auto key = setting("CHATSERVER_TURN_SECRET");
    if (!validHost(host) || key.size() != 64 ||
        key.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return {};

    // coturn REST: use the literal ASCII secret (not hex-decoded bytes).
    // A random suffix avoids sending chat accounts or room IDs to coturn.
    constexpr int ttl = 900;
    unsigned char nonce[12];
    if (RAND_bytes(nonce, sizeof(nonce)) != 1) return {};
    std::string name = std::to_string(std::time(nullptr) + ttl) + ":";
    const char digits[] = "0123456789abcdef";
    for (const auto byte : nonce) {
        name += digits[byte >> 4];
        name += digits[byte & 15];
    }
    unsigned char digest[EVP_MAX_MD_SIZE], encoded[4*((EVP_MAX_MD_SIZE+2)/3)+1];
    unsigned int size = 0;
    if (!HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()),
              reinterpret_cast<const unsigned char*>(name.data()), name.size(),
              digest, &size) || size != 20) return {};
    if (EVP_EncodeBlock(encoded, digest, static_cast<int>(size)) != 28) return {};
    Json::Value result;
    result["host"] = host;
    result["ttl"] = ttl;
    result["username"] = name;
    result["credential"] = reinterpret_cast<const char*>(encoded);
    return result;
}
