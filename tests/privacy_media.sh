#!/bin/sh
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/check.cpp" <<'CPP'
#include <cassert>
#include "MediaStorage.h"
#include <filesystem>
#include <string>
#include <fstream>
struct PrivacyMessageState {
 int messageType;
 std::string mediaOwnerId,mediaName;
};
CPP
sed -n '/^bool safePathSegment(/,/^void expireUnreadPrivacyMessage(/{ /^void expireUnreadPrivacyMessage(/!p; }' ChatManageController.cpp >> "$tmp/check.cpp"
cat >> "$tmp/check.cpp" <<'CPP'
int main(){
 namespace fs=std::filesystem;
 fs::create_directories("imageData/test");
 fs::create_directories("videoData/test");
 std::ofstream("imageData/test/v.mp4.cover.jpg");
 std::ofstream("videoData/test/v.mp4");
 std::ofstream("imageData/test/keep.jpg");
 removePrivacyMedia({4,"test","v.mp4"});
 assert(!fs::exists("videoData/test/v.mp4"));
 assert(!fs::exists("imageData/test/v.mp4.cover.jpg"));
 assert(fs::exists("imageData/test/keep.jpg"));
}
CPP
c++ -std=c++17 -I. -I/opt/homebrew/include -L/opt/homebrew/lib "$tmp/check.cpp" MediaStorage.cpp -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" -lcrypto -ljsoncpp -o "$tmp/check"
cd "$tmp"
./check
