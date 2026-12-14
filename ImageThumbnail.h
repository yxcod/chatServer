#pragma once
#include <filesystem>
#include <string>

namespace api::thumbnail {
// Called on the dedicated preview worker. An empty result asks the controller
// to serve the source, e.g. when the OS lacks the codec for a legacy image.
std::string jpeg(const std::filesystem::path& path, const std::string& sourceEtag,
                 bool privacy);
}
