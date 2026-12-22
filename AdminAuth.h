#pragma once
#include "AdminModel.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <stdexcept>
namespace consoleapp
{
inline std::string hex(const unsigned char *p, size_t size)
{
    const char *digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i)
    {
        out += digits[p[i] >> 4];
        out += digits[p[i] & 15];
    }
    return out;
}
inline std::string randomSession()
{
    unsigned char bytes[32];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1)
        throw std::runtime_error("random");
    return hex(bytes, sizeof(bytes));
}
inline bool equalSecret(const std::string &a, const std::string &b)
{
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}
inline bool passwordMatches(const std::string &password, const std::string &salt, const std::string &hash)
{
    unsigned char out[32];
    return PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                             reinterpret_cast<const unsigned char *>(salt.data()),
                             static_cast<int>(salt.size()), 600000, EVP_sha256(), 32, out) == 1 &&
           equalSecret(hex(out, 32), hash);
}
inline std::string totp(const std::string &key, Millis step)
{
    unsigned char data[8], digest[EVP_MAX_MD_SIZE];
    for (int i = 7; i >= 0; --i, step >>= 8)
        data[i] = static_cast<unsigned char>(step);
    unsigned len = 0;
    if (!HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), data, 8, digest, &len) || len != 20)
        throw std::runtime_error("totp");
    const auto p = digest + (digest[19] & 15);
    int code = ((p[0] & 127) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
    return std::to_string(1000000 + code % 1000000).substr(1);
}
} // namespace consoleapp
