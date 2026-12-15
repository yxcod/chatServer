#pragma once

#include <cstdint>
#include <string>
#include <utility>

class UserSpaceModel
{
public:
    const std::string& getOwnerUserName() const noexcept { return ownerUserName_; }
    const std::string& getCoverImageUrl() const noexcept { return coverImageUrl_; }
    const std::string& getRecentGames() const noexcept { return recentGames_; }
    void setRecentGames(std::string value) { recentGames_ = std::move(value); }
    std::uint64_t getCreatedAt() const noexcept { return createdAt_; }
    std::uint64_t getUpdatedAt() const noexcept { return updatedAt_; }

    void setOwnerUserName(std::string value) { ownerUserName_ = std::move(value); }
    void setCoverImageUrl(std::string value) { coverImageUrl_ = std::move(value); }
    void setCreatedAt(std::uint64_t value) noexcept { createdAt_ = value; }
    void setUpdatedAt(std::uint64_t value) noexcept { updatedAt_ = value; }

private:
    std::string ownerUserName_;
    std::string coverImageUrl_;
    std::string recentGames_; // JSON object: game ID -> server time in milliseconds
    std::uint64_t createdAt_{0};
    std::uint64_t updatedAt_{0};
};
