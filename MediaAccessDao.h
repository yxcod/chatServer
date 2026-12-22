#pragma once
#include <string>

class MediaAccessDao {
public:
    // Types follow chat message types: image 2, voice 3, video 4, document 5.
    bool mayRead(const std::string& actor, const std::string& owner,
                 const std::string& name, int type) const;
};
