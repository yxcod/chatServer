#pragma once
#include <json/json.h>
#include <string>

// Return null when TURN is disabled or this binding is ineligible. Only the
// authenticated stream response may carry this object. Never log it.
Json::Value gameTurnConfig(bool secureChat, bool secureStream,
                           const std::string& user, const std::string& roomId);
