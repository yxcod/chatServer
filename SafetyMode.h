#pragma once
#include "AdminAuth.h"
#include <openssl/pem.h>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace consoleapp
{
// Count operations, not idle sockets. An asynchronous HTTP callback can finish on another thread.
class SafetyGate
{
    std::mutex mutex;
    std::condition_variable drained;
    bool closed = false;
    unsigned active = 0;
    struct Lease {
        SafetyGate &gate;
        explicit Lease(SafetyGate &g) : gate(g) {}
        ~Lease() {
            std::lock_guard<std::mutex> lock(gate.mutex);
            if (!--gate.active) gate.drained.notify_all();
        }
    };
public:
    std::shared_ptr<void> enter()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (closed) return {};
        auto token = std::make_shared<Lease>(*this);
        ++active;
        return token;
    }
    bool close()
    {
        std::unique_lock<std::mutex> lock(mutex);
        closed = true;
        if (drained.wait_for(lock, std::chrono::seconds(4), [&]{return !active;})) return true;
        closed = false;
        return false;
    }
    void open()
    {
        std::lock_guard<std::mutex> lock(mutex);
        closed = false;
    }
};
inline SafetyGate safetyGate;

struct SafetyChallenge
{
    using Clock = std::chrono::steady_clock;
    std::string token, session;
    Clock::time_point issued;
    bool consume(const std::string &cookie, const std::string &value, Clock::time_point now = Clock::now())
    {
        if (token.empty() || !equalSecret(token, value) || !equalSecret(cookie, session) ||
            now < issued + std::chrono::seconds(10) || now >= issued + std::chrono::minutes(2))
            return false;
        token.clear();
        session.clear();
        return true;
    }
};

// The app verifies this signed high-water mark before changing any local history.
// The signing key is never served, logged or committed.
inline std::string signGeneration(const std::string &path, Millis generation)
{
    std::unique_ptr<BIO, decltype(&BIO_free)> file(BIO_new_file(path.c_str(), "rb"), BIO_free);
    if (!file) throw std::runtime_error("Missing safety key");
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        PEM_read_bio_PrivateKey(file.get(), nullptr, nullptr, nullptr), EVP_PKEY_free);
    unsigned char der[512], digest[32];
    unsigned char *p = der;
    if (!key || EVP_PKEY_base_id(key.get()) != EVP_PKEY_RSA || EVP_PKEY_bits(key.get()) != 2048 ||
        i2d_PUBKEY(key.get(), nullptr) != 294 || i2d_PUBKEY(key.get(), &p) != 294 ||
        EVP_Digest(der, 294, digest, nullptr, EVP_sha256(), nullptr) != 1 ||
        hex(digest, 32) != "7547cf0a9a193ccb0da1751a6a218d07a0a5b1209dd7f58e94c0746eb1f0f37e")
        throw std::runtime_error("Incorrect safety key");
    const auto data = "bigchat/chat-generation/v1/" + std::to_string(generation);
    unsigned char sig[256];
    size_t len = sizeof(sig);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1 ||
        EVP_DigestSignUpdate(ctx.get(), data.data(), data.size()) != 1 ||
        EVP_DigestSignFinal(ctx.get(), sig, &len) != 1 || len != sizeof(sig))
        throw std::runtime_error("Safety signature failed");
    return hex(sig, len);
}
}
