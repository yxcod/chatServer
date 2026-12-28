#pragma once
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <openssl/evp.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace transfer {
using Size = std::uint64_t;
constexpr Size chunk = 960 * 1024;
constexpr Size limit = 4ULL * 1024 * 1024 * 1024;
inline bool number(std::string_view text, Size& result) {
    if (text.empty()) return false;
    auto end = text.data() + text.size();
    auto n = std::from_chars(text.data(), end, result);
    return n.ec == std::errc{} && n.ptr == end;
}
inline bool digestValid(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}
class Hash {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free};
public:
    Hash() {
        if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
            throw std::runtime_error("SHA-256 initialization");
    }
    void add(std::string_view bytes) {
        if (EVP_DigestUpdate(ctx.get(), bytes.data(), bytes.size()) != 1)
            throw std::runtime_error("SHA-256 update");
    }
    std::string finish() {
        unsigned char bytes[EVP_MAX_MD_SIZE];
        unsigned count = 0;
        if (EVP_DigestFinal_ex(ctx.get(), bytes, &count) != 1 || count != 32)
            throw std::runtime_error("SHA-256 final");
        std::string s;
        constexpr auto digits = "0123456789abcdef";
        for (unsigned i=0; i<count; ++i) {
            s += digits[bytes[i] >> 4];
            s += digits[bytes[i] & 15];
        }
        return s;
    }
};
inline std::string hash(std::string_view data) {
    Hash h;
    h.add(data);
    return h.finish();
}
inline std::string fileHash(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    Hash h;
    std::array<char,65536> block;
    while (in) {
        in.read(block.data(),block.size());
        if (in.gcount()) h.add({block.data(),static_cast<size_t>(in.gcount())});
    }
    if (!in.eof() || in.bad()) throw std::runtime_error("SHA-256 read");
    return h.finish();
}

// Only a single interval is served. Unknown units and multi-range requests
// fall back to a complete representation. A stale If-Range must never append.
struct Range {
    int status;
    Size offset, length;
};
inline Range selectRange(Size total, std::string_view header, std::string_view validator,
                         std::string_view tag) {
    if (header.substr(0,6)!="bytes=" || header.find(',')!=std::string_view::npos ||
        (!validator.empty() && validator!=tag)) return {200,0,total};
    header.remove_prefix(6);
    const auto dash=header.find('-');
    if (!total || dash==std::string_view::npos) return {416,0,0};
    Size start=0, end=total-1;
    if (!dash) {
        Size suffix=0;
        if (!number(header.substr(1),suffix) || !suffix) return {416,0,0};
        start=suffix>=total?0:total-suffix;
    } else {
        if (!number(header.substr(0,dash),start) || start>=total ||
            (dash+1<header.size() && !number(header.substr(dash+1),end)) || end<start)
            return {416,0,0};
        if (end>=total) end=total-1;
    }
    return {206,start,end-start+1};
}
}
