#pragma once
#include <filesystem>
#include <string>
#include <optional>

namespace api::thumbnail {
unsigned sideFor(const std::string& requested);
unsigned uploadSide(const std::string& name);
std::string version(const std::filesystem::path& path);
std::string validator(const std::string& sourceVersion, unsigned side);

struct ByteRange {
    std::size_t offset, length;
    std::string contentRange;
};
// Single byte range. Unsupported/malformed requests fall back to a full 200.
std::optional<ByteRange> rangeFor(std::size_t total, const std::string& range,
    const std::string& ifRange, const std::string& tag, bool privacy);

// Uploaded private media stays private even if a download omits its flag.
bool markPrivate(const std::filesystem::path& path) noexcept;
bool isPrivate(const std::string& sourceVersion, const std::filesystem::path& source = {});
void forgetPrivate(const std::string& sourceVersion, const std::filesystem::path& source = {}) noexcept;
void erase(const std::filesystem::path& path) noexcept;

// On the preview worker only. An empty result means serve the original.
std::string jpeg(const std::filesystem::path& path, const std::string& sourceEtag,
                 bool privacy, unsigned side = 448);
}
