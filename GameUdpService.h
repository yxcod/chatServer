#pragma once
#include <string>

// One optional datagram path per authenticated game stream. Reliable control,
// checkpoints and results continue to use the existing WebSockets.
namespace gameudp {
int open(const std::string& user, const std::string& room, const std::string& grant);
void revoke(const std::string& user);
// True only when this frame can omit the redundant WebSocket copy.
bool frame(const std::string& user, const std::string& room, const std::string& json);
}
