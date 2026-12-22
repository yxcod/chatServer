#pragma once
#include <filesystem>
#include <string>

namespace api::thumbnail {
unsigned sideFor(const std::string& requested);
unsigned uploadSide(const std::string& name);
std::string version(const std::filesystem::path& path);
std::string validator(const std::string& sourceVersion, unsigned side);

// Uploaded private media stays private even if a download omits its flag.
bool markPrivate(const std::filesystem::path& path) noexcept;
bool isPrivate(const std::string& sourceVersion);
void forgetPrivate(const std::string& sourceVersion) noexcept;
void erase(const std::filesystem::path& path) noexcept;

// On the preview worker only. An empty result means serve the original.
std::string jpeg(const std::filesystem::path& path, const std::string& sourceEtag,
                 bool privacy, unsigned side = 448);
}
