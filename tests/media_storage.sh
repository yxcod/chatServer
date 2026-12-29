#!/bin/sh
# Simulated volume inventory and free space, real I/O confined to mktemp.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.cpp" <<'CPP'
#include "MediaStorage.h"
#include "NodePlan.h"
#include <cassert>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <thread>
using namespace media;
namespace fs=std::filesystem;
int main() {
    for(auto name:{"C","D","E","F"}) fs::create_directory(name);
    const auto home=fs::absolute("C");
    std::vector<Disk> disks{{"d","D:",fs::absolute("D"),false},
                            {"e","E:",fs::absolute("E")},{"f","F:",fs::absolute("F")}};
    const auto scan=[&]{return disks;};
    std::map<std::string,Bytes> free{{"C",reserve+8},{"D",reserve*2},
                                     {"E",reserve+30},{"F",reserve-1}};
    const auto space=[&](const Path& p)->Bytes {
        auto key=p.lexically_relative(fs::current_path());
        return free.at(key.begin()->string());
    };
    std::vector<Event> audit;
    const auto log=[&](Event e){audit.push_back(e);};
    const Path old="imageData/user/old.jpg", movie="videoData/user/clip.mp4";
    {
        Storage first(home,scan,space);
        assert(first.start()==home);
        assert(first.save({{old,"12345678"}}).outcome==Outcome::saved);
        assert(first.find(old)==home/old);
        cluster::plan.media=false;
        auto shared=fs::absolute("remote");
        cluster::plan.mounts={shared};
        assert(first.find(old).empty());
        fs::create_directories((shared/old).parent_path());
        std::ofstream(shared/old)<<"remote";
        assert(first.find(old)==shared/old);
        cluster::plan.mounts.push_back(home);
        assert(first.find(old).empty()); // ambiguous, never delete either copy
        cluster::plan=cluster::Plan{};
        assert(first.find(old)==home/old);
        assert(first.save({{"fileData/../invalid","test"}}).outcome==Outcome::failed);
        const auto r=first.save({{movie,"0123456789"}});
        assert(r.outcome==Outcome::saved && first.status().active=="E:");
        assert(first.find(movie)==r.files[0] && first.find(old)==home/old);
        assert(!fs::exists(home/movie) && fs::is_empty("D"));
        assert(first.save({{movie,"other"}}).outcome==Outcome::conflict);
        // Keep the event even when the audit database is unavailable.
        try { first.monitor([](Event){throw 5;}); assert(false); } catch(int){}
    }
    Storage second(home,scan,space);
    second.start();
    assert(second.save({{"fileData/u/NUL.txt","abc"}}).outcome==Outcome::failed);
    assert(second.save({{"imageData/u/invalid?name","abc"}}).outcome==Outcome::failed);
    assert(!second.find(old).empty());
    second.monitor(log); second.monitor(log);
    assert(audit.size()==1 && audit[0].kind=="mediaSwitch");
    assert(fs::file_size(second.find(movie))==10);
    auto album=second.save({{"groupResourceData/1/new","data"},{"groupResourceData/1/cover","cover"}});
    assert(album.outcome==Outcome::saved && album.files[0].parent_path()==album.files[1].parent_path());
    free["C"]=reserve-1;
    free["E"]=reserve-1;
    second.monitor(log); second.monitor(log);
    assert(second.status().blocked && audit.size()==2 && audit.back().kind=="mediaFull");
    for(auto name:{"audioData/u/a.m4a","imageData/u/a.jpg","fileData/u/file","groupResourceData/1/g"}) {
        assert(second.save({{name,"data"}}).outcome==Outcome::full);
        assert(second.find(name).empty());
    }
    assert(!second.canReceive(100));
    assert(second.find(old)==home/old && !second.find(movie).empty());
    second.monitor(log);assert(audit.size()==2);
    free["C"]=0;
    second.monitor(log);
    assert(second.status().spoolLow);
    free["C"]=reserve-1;
    free["F"]=reserve+40;
    second.monitor(log);second.monitor(log);
    assert(!second.status().blocked && second.status().active=="F:");
    assert(audit.size()==4 && audit[2].kind=="mediaSwitch" && audit[3].kind=="mediaReady");
    auto e=disks[1];disks.erase(disks.begin()+1);
    second.monitor(log);
    assert(second.find(movie).empty() && second.status().missing==1);
    fs::rename("E","G");
    e.root=fs::absolute("G");e.label="G:";free["G"]=reserve+100;
    disks.push_back(e);second.monitor(log);
    assert(!second.find(movie).empty() && !second.status().missing);
    // While F: has a 30-byte write in flight, a concurrent 20 bytes must use G:.
    std::promise<void> entered,release;
    Result one;
    std::thread t([&]{
        one=second.save({{"fileData/u/a","123456789012345678901234567890"}},
            [&](const Path&){entered.set_value();release.get_future().wait();return true;});
    });
    entered.get_future().wait();
    const auto two=second.save({{"audioData/u/b","12345678901234567890"}});
    release.set_value();t.join();
    assert(one.outcome==Outcome::saved && two.outcome==Outcome::saved);
    assert(one.files[0].string().find("/F/")!=std::string::npos);
    assert(two.files[0].string().find("/G/")!=std::string::npos);
    // Simulate failed staging on G:, retry once on F:, no partial files.
    int calls=0;
    auto retry=second.save({{"imageData/u/photo","content"}},[&](const Path&){return ++calls>1;});
    assert(retry.outcome==Outcome::saved && calls==2);
    assert(second.find("imageData/u/photo")==retry.files.front());
    for(const auto& item:fs::recursive_directory_iterator("."))
        assert(item.path().extension()!=".uploading");
    // D: is the working volume. A size hint alone must not switch to C:.
    free["D"]=reserve+1;
    free["C"]=reserve*2;
    Storage onD(fs::absolute("D"),[&]{
        return std::vector<Disk>{{"c","C:",home}};
    },space);
    onD.start();
    assert(onD.canReceive(1024*1024) && fs::is_empty("D"));
    assert(onD.save({{"fileData/u/x","xx"}}).outcome==Outcome::saved);
    assert(onD.status().active=="C:");
    // Staging can consume the last bytes after a successful reservation.
    free["D"]=0;
    const Path interrupted="imageData/u/partial";
    auto noRoom=onD.save({{interrupted,"image"}},[&](const Path&){
        free["C"]=reserve-1;
        return true;
    });
    assert(noRoom.outcome==Outcome::full && onD.find(interrupted).empty());
    assert(!onD.canReceive(1024*1024));
    assert(std::string(fullMessage)=="服务器空间不足发送失败");
    std::ofstream(home/"config/media-volumes.json") << "{";
    Storage corrupt(home,scan,space);
    corrupt.start();
    assert(corrupt.status().blocked && corrupt.find(old)==home/old);
    assert(corrupt.save({{"imageData/u/q","q"}}).outcome==Outcome::full);
    std::cout<<"media storage: OK\n";
}
CPP
${CXX:-c++} -std=c++17 -pthread -I. -I/opt/homebrew/include -L/opt/homebrew/lib MediaStorage.cpp "$tmp/test.cpp" -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" -lcrypto -ljsoncpp -o "$tmp/test"
cd "$tmp"
./test
