#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace consoleapp
{
// The only supported proxy is a single local Caddy hop. Never retain a
// reference to the request, or accept a client-supplied chain from port 5555.
inline std::string loginAddress(const std::string &peer, const std::string &forwarded)
{
    const bool local = peer == "127.0.0.1" || peer == "::1" || peer == "::ffff:127.0.0.1";
    const auto &ip = local ? forwarded : peer;
    if (ip.size() > 45 || ip.find_first_not_of("0123456789abcdefABCDEF:.") != std::string::npos)
        return {};
    return ip;
}

// Read the open ip2region XDB v3 files on the single admin worker. Only
// the prefix's index interval and the matching label are read for a login.
class LoginRegion
{
    using Byte = unsigned char;
    static std::uint32_t le16(const Byte *p) { return p[0] | (p[1] << 8); }
    static std::uint32_t le32(const Byte *p) { return le16(p) | (le16(p + 2) << 16); }

    static std::string label(const std::string &data)
    {
        // Country|Province|City|ISP|ISO. Omit empty and repeated subdivisions.
        std::string text, previous;
        size_t begin = 0;
        for (int i = 0; i < 3; ++i)
        {
            const auto end = data.find('|', begin);
            if (end == std::string::npos) return {};
            const auto part = data.substr(begin, end - begin);
            begin = end + 1;
            if (part == "Reserved") return {};
            if (part.empty() || part == "0" || part == previous) continue;
            if (!text.empty()) text += " / ";
            text += part;
            previous = part;
        }
        if (text.size() > 240) return {};
        for (unsigned char c : text)
            if (c < 32 || c == 127) return {};
        return text;
    }

    struct Database
    {
        std::ifstream file;
        std::uint32_t first = 0, last = 0;
        static constexpr std::uint32_t dataStart = 256 + 65536 * 8;

        bool read(std::uint32_t offset, void *buffer, std::size_t count)
        {
            file.clear();
            return bool(file.seekg(offset).read(static_cast<char *>(buffer), count));
        }
        bool open(const std::filesystem::path &path, unsigned version)
        {
            file = std::ifstream(path, std::ios::binary | std::ios::ate);
            const auto size = file.tellg();
            Byte h[20];
            first = 0;
            if (!read(0, h, sizeof h) || le16(h) != 3 || le16(h + 16) != version || le16(h + 18) != 4)
                return false;
            const auto start = le32(h + 8);
            last = le32(h + 12);
            const unsigned stride = version == 4 ? 14 : 38;
            if (start < dataStart || last < start || (last - start) % stride ||
                std::int64_t(last) + stride != std::streamoff(size))
                return false;
            first = start;
            return true;
        }
        std::string search(const Byte *ip, unsigned width)
        {
            const unsigned stride = width * 2 + 6;
            Byte row[38];
            if (!first || !read(256 + (ip[0] * 256 + ip[1]) * 8, row, 8)) return {};
            const auto lo = le32(row), hi = le32(row + 4);
            if (lo < first || hi < lo || hi > last || (lo - first) % stride || (hi - lo) % stride)
                return {};
            unsigned left = 0, right = (hi - lo) / stride + 1;
            while (left < right)
            {
                const auto mid = left + (right - left) / 2;
                if (!read(lo + mid * stride, row, stride)) return {};
                // IPv4 ranges are little-endian, IPv6 uses network order.
                if (width == 4)
                {
                    std::reverse(row, row + 4);
                    std::reverse(row + 4, row + 8);
                }
                if (std::memcmp(ip, row, width) < 0)
                    right = mid;
                else if (std::memcmp(ip, row + width, width) > 0)
                    left = mid + 1;
                else
                {
                    const auto length = le16(row + width * 2), offset = le32(row + width * 2 + 2);
                    if (!length || length > 1024 || offset < dataStart || offset >= first ||
                        length > first - offset) return {};
                    std::string data(length, '\0');
                    return read(offset, data.data(), length) ? label(data) : std::string{};
                }
            }
            return {};
        }
    } v4, v6;

  public:
    bool open(const std::filesystem::path &dir)
    {
        const bool ipv4 = v4.open(dir / "ip2region_v4.xdb", 4);
        const bool ipv6 = v6.open(dir / "ip2region_v6.xdb", 6);
        return ipv4 && ipv6;
    }
    std::string lookup(const std::string &ip)
    {
        if (ip.empty()) return {};
        Byte bytes[16];
        const Byte *p = bytes;
        if (inet_pton(AF_INET, ip.c_str(), bytes) != 1)
        {
            if (inet_pton(AF_INET6, ip.c_str(), bytes) != 1) return {};
            constexpr Byte mapped[12] = {0,0,0,0,0,0,0,0,0,0,255,255};
            if (std::memcmp(bytes, mapped, 12) != 0)
            {
                if ((bytes[0] & 0xe0) != 0x20 ||
                    (bytes[0] == 0x20 && bytes[1] == 1 && bytes[2] == 0x0d && bytes[3] == 0xb8))
                    return {};
                return v6.search(bytes, 16);
            }
            p += 12;
        }
        if (!p[0] || p[0] == 10 || p[0] == 127 || p[0] >= 224 ||
            (p[0] == 100 && (p[1] & 192) == 64) || (p[0] == 169 && p[1] == 254) ||
            (p[0] == 172 && (p[1] & 240) == 16) || (p[0] == 192 && p[1] == 168) ||
            (p[0] == 198 && (p[1] & 254) == 18)) return {};
        return v4.search(p, 4);
    }
};
} // namespace consoleapp
