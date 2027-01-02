#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
echo '#include <string>
#include <cassert>' > "$tmp/test.cpp"
sed -n '/constexpr std::size_t kMaxImageBytes/,/constexpr std::size_t kMaxVideoBytes/p' FilesController.cpp >> "$tmp/test.cpp"
cat >> "$tmp/test.cpp" <<'CPP'
int main() {
 constexpr std::size_t mb = 1024 * 1024;
 assert(isMomentPhoto("a_b","a_b_moment_123456789_8.webp"));
 assert(!isMomentPhoto("a","b_moment_123_0.png"));
 assert(!isMomentPhoto("a","a_moment_123_0_cover.jpg"));
 assert(!isMomentPhoto("a","a_moment_123_.jpg"));
 assert(!isMomentPhoto("a","a_moment_x_0.jpg"));
 assert(!isMomentPhoto("a","a_moment_123_0.jpg.exe"));
 assert(!imageSizeAllowed(0,true));
 assert(imageSizeAllowed(50*mb,true));
 assert(!imageSizeAllowed(50*mb+1,true));
 assert(imageSizeAllowed(5*mb,false));
 assert(!imageSizeAllowed(5*mb+1,false));
}
CPP
c++ -std=c++17 "$tmp/test.cpp" -o "$tmp/test"
"$tmp/test"
