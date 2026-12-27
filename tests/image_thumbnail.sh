#!/bin/sh
# Native ImageIO regression check for the Mac development machine.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 - "$tmp" <<'PY'
import os, struct, sys, zlib
def chunk(kind, body):
    return struct.pack(">I",len(body))+kind+body+struct.pack(">I",zlib.crc32(kind+body))
for w,h in [(1024,1024),(1200,600),(600,1200)]:
    raw=b''.join(b'\0'+os.urandom(w*4) for _ in range(h))
    with open(sys.argv[1]+'/'+str(w)+'.png','wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>2I5B',w,h,8,6,0,0,0))+
                chunk(b'IDAT',zlib.compress(raw,1))+chunk(b'IEND',b''))
PY
sips -s format jpeg "$tmp/1200.png" --out "$tmp/rotated.jpg" >/dev/null
python3 - "$tmp/rotated.jpg" <<'PY'
import pathlib, struct, sys
p = pathlib.Path(sys.argv[1])
data = p.read_bytes()
exif = b'Exif\0\0' + bytes.fromhex('49492a0008000000010012010300010000000600000000000000')
p.write_bytes(data[:2] + b'\xff\xe1' + struct.pack('>H',len(exif)+2) + exif + data[2:])
PY
${CXX:-c++} -std=c++17 -I. -O2 ImageThumbnail.cpp -framework ImageIO -framework CoreGraphics -framework CoreFoundation -x c++ - -o "$tmp/check" <<'CPP'
#include "ImageThumbnail.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <chrono>
#include <thread>
#include <map>
using namespace api::thumbnail;
int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    fs::current_path(argv[1]);
    assert(sideFor("2") == 448 && sideFor("9999999") == 448 && sideFor("320") == 320);
    assert(uploadSide("head_123.jpg") == 128 && uploadSide("a_moment_123.png") == 320);
    assert(uploadSide("a_space_cover_1.png") == 960 && uploadSide("chat.png") == 448);
    const auto tag = version("1024.png");
    const auto part = rangeFor(1000,"bytes=200-",tag,tag,false);
    assert(part && part->offset == 200 && part->length == 800 &&
           part->contentRange == "bytes 200-999/1000");
    assert(rangeFor(1000,"bytes=25-66","",tag,false)->length == 42);
    assert(rangeFor(1000,"bytes=990-1000",tag,tag,false)->length == 10);
    assert(!rangeFor(1000,"bytes=200-",tag,tag,true));
    assert(!rangeFor(1000,"bytes=200-",tag,validator(tag,320),false));
    for(const auto* value:{"","bytes=-","bytes=1200-","bytes=1-0","bytes=1-2,4-5",
                          "bytes=1-x","bytes=18446744073709551617-"}) {
        assert(!rangeFor(1000,value,tag,tag,false));
    }
    assert(validator(tag, 320) != validator(tag, 448) && validator(tag, 0) == tag);
    const fs::path cache = ".bigchat-previews-v2";
    const auto entries = [&] {
        std::map<fs::path, fs::file_time_type> files;
        if (fs::exists(cache)) for (const auto& entry : fs::directory_iterator(cache)) {
            if (entry.path().extension() != ".bcp") continue;
            assert(entry.file_size() <= 128*1024);
            files[entry.path()] = entry.last_write_time();
        }
        return files;
    };
    const auto ext = fs::path("BigChatMedia-fixture") / "imageData" / "u" / "test.jpg";
    fs::create_directories(ext.parent_path());
    fs::copy_file("1024.png", ext);
    const auto externalTag=version(ext);
    assert(markPrivate(ext) && isPrivate(externalTag, ext) && !isPrivate(externalTag));
    assert(!jpeg(ext,externalTag,false).empty() && entries().empty());
    forgetPrivate(externalTag,ext);
    assert(!isPrivate(externalTag,ext));
    assert(markPrivate("1024.png") && isPrivate(tag));
    assert(!jpeg("1024.png", tag, false).empty() && entries().empty());
    forgetPrivate(tag);
    assert(!isPrivate(tag));
    assert(!jpeg("1024.png", tag, true).empty() && entries().empty());
    for (unsigned side : {128,320,448,960}) {
        const auto data = jpeg("1024.png", tag, false, side);
        assert(!data.empty());
        std::ofstream(std::to_string(side)+".jpg", std::ios::binary).write(data.data(),data.size());
    }
    const auto before = entries();
    assert(before.size() >= 3 && before.size() <= 4);
    // A fresh worker has no memory entries. A disk hit must not rewrite the file.
    std::thread fresh([&] { assert(!jpeg("1024.png", tag, false, 320).empty()); });
    fresh.join();
    assert(entries() == before);
    fs::copy_file("1200.png", "replace.png");
    const auto old = jpeg("replace.png",version("replace.png"),false,128);
    fs::copy_file("1024.png","replace.png",fs::copy_options::overwrite_existing);
    assert(old != jpeg("replace.png",version("replace.png"),false,128));
    fs::remove("replace.png");
    erase("replace.png");
    erase("1024.png");
    assert(entries().empty());
    for(const auto& name:{"1024","1200","600"}) {
        const auto path=std::string(name)+".png";
        const auto start=std::chrono::steady_clock::now();
        const auto data=jpeg(path,"1",false);
        assert(data.size()>2 && data.substr(0,2)=="\xff\xd8" && data.size()<100*1024);
        std::cout<<path<<" "<<fs::file_size(path)<<" -> "<<data.size()<<" bytes in "
                 <<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" ms\n";
        assert(data==jpeg(path,"1",false));
        std::ofstream(path+".jpg",std::ios::binary).write(data.data(),data.size());
    }
    const auto rotated=jpeg("rotated.jpg","v",false);
    assert(!rotated.empty());
    std::ofstream("portrait.jpg",std::ios::binary).write(rotated.data(),rotated.size());
    const auto first=jpeg("600.png","1",false);
    fs::copy_file("1200.png","600.png",fs::copy_options::overwrite_existing);
    assert(jpeg("600.png","1",true)!=first); // privacy bypasses the cache
    assert(jpeg("600.png","2",false)!=first);
    std::ofstream("broken.png")<<"bad";
    assert(jpeg("broken.png","1",false).empty());
    if(argc>2){
        auto out=jpeg(argv[2],"test",true);
        assert(!out.empty());
        std::cout<<fs::file_size(argv[2])<<" -> "<<out.size()<<" bytes\n";
        std::ofstream("extra.jpg",std::ios::binary).write(out.data(),out.size());
    }
}
CPP
"$tmp/check" "$tmp" "$@"
dimensions() { sips -g pixelWidth -g pixelHeight "$1" | awk '/pixelWidth/{w=$2}/pixelHeight/{print w"x"$2}'; }
for side in 128 320 448 960; do
    test "$(dimensions "$tmp/$side.jpg")" = "${side}x${side}"
done
test "$(dimensions "$tmp/1024.png.jpg")" = 448x448
test "$(dimensions "$tmp/1200.png.jpg")" = 448x224
test "$(dimensions "$tmp/600.png.jpg")" = 224x448
test "$(dimensions "$tmp/portrait.jpg")" = 224x448
if [ -f "$tmp/extra.jpg" ]; then dimensions "$tmp/extra.jpg"; fi
