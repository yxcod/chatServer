#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Synthetic v3 files exercise index bounds and byte order without downloading data.
python3 - "$tmp" <<'PY'
from pathlib import Path
from struct import pack
from ipaddress import ip_address
import sys
for version, address in [(4, '8.8.8.8'), (6, '2001:4860:4860::8888')]:
    ip = ip_address(address).packed
    stride = 2 * len(ip) + 6
    start = 256 + 65536 * 8
    data = '中国|江苏省|南京市|运营商|CN'.encode()
    first = start + len(data)
    last = first + stride
    header = pack('<HHIIIHH', 3, 1, 0, first, last, version, 4)
    prefix = 256 + int.from_bytes(ip[:2], 'big') * 8
    path = Path(sys.argv[1]) / f'ip2region_v{version}.xdb'
    with path.open('wb') as f:
        f.write(header)
        f.seek(prefix)
        f.write(pack('<II', first, last))
        f.seek(start)
        f.write(data)
        for n in (0, 1):
            point = ip[:-1] + bytes([ip[-1] + n])
            if version == 4:
                point = point[::-1]
            f.write(point * 2 + pack('<HI', len(data), start if n == 0 else 0xffffffff))
PY
${CXX:-c++} -std=c++17 -Wall -Wextra -I. -x c++ - -o "$tmp/check" <<'CPP'
#include "LoginRegion.h"
#include <cassert>
#include <iostream>
using namespace consoleapp;
int main(int argc, char **argv)
{
    LoginRegion db;
    assert(!db.open(std::filesystem::path(argv[1]) / "missing"));
    assert(db.lookup("8.8.8.8").empty());
    assert(db.open(argv[1]));
    const std::string expected = "中国 / 江苏省 / 南京市";
    assert(db.lookup(loginAddress("127.0.0.1", "8.8.8.8")) == expected);
    assert(db.lookup(loginAddress("::1", "2001:4860:4860::8888")) == expected);
    assert(db.lookup(loginAddress("::ffff:8.8.8.8", "1.1.1.1")) == expected);
    assert(loginAddress("1.1.1.1", "8.8.8.8") == "1.1.1.1");
    for (auto s : {"8.8.8.8, 1.1.1.1", "8.8.8.8:80", "invalid", "8.8.8.7", "8.8.8.9",
                   "::1", "10.0.0.1", "198.18.0.146", "192.168.1.1", "2001:4860:4860::8889"})
        assert(db.lookup(loginAddress("127.0.0.1", s)).empty());
    if (argc > 2)
    {
        assert(db.open(argv[2]));
        for (auto ip : {"114.114.114.114", "223.5.5.5", "8.8.8.8", "2001:4860:4860::8888"})
        {
            const auto region = db.lookup(ip);
            assert(!region.empty() && region.find('|') == std::string::npos);
            std::cout << region << '\n';
        }
    }
}
CPP
"$tmp/check" "$tmp" "$@"
