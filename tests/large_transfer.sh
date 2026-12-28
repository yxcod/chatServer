#!/bin/sh
# Simulated volume inventory and free space, real I/O confined to mktemp.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.cpp" <<'CPP'
#include "MediaStorage.h"
#include "LargeTransfer.h"
#include <cassert>
#include <cstdlib>
#include <chrono>
#include <iostream>
#include <future>
namespace fs=std::filesystem;
using namespace media;
using Action=Upload::Action;
int main() {
    using transfer::selectRange;
    const auto n=transfer::limit;
    assert(selectRange(n,"bytes=4294967295-","","tag").length==1);
    assert(selectRange(n,"bytes=4294967296-","","tag").status==416);
    assert(selectRange(n,"bytes=18446744073709551616-","","tag").status==416);
    assert(selectRange(n,"bytes=-100","","tag").offset==n-100);
    assert(selectRange(n,"bytes=-0","","tag").status==416);
    assert(selectRange(n,"bytes=100-99","","tag").status==416);
    assert(selectRange(n,"bytes=0-1","tag","tag").length==2);
    assert(selectRange(n,"bytes=0-1","old","tag").status==200);
    assert(selectRange(n,"bytes=0-1,2-3","","tag").status==200);
    assert(selectRange(10,"bytes=2-99","","tag").length==8);
    assert(selectRange(0,"bytes=0-","","tag").status==416);
    assert(transfer::hash("abc")=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    fs::create_directory("C"); fs::create_directory("D");
    const auto home=fs::absolute("C"), extra=fs::absolute("D");
    Bytes a=reserve+3,b=reserve*2;
    auto space=[&](const Path& path){return path.lexically_relative(home).begin()->string()==".."?b:a;};
    auto scan=[&]{return std::vector<Disk>{{"d","D:",extra}};};
    const auto key=transfer::hash("alice");
    Upload u{"fileData/alice/test.bin",key,transfer::hash("abcdef"),6,0,Action::append,"abc",false};
    {
        Storage s(home,scan,space);
        s.start();
        auto bad=u;
        bad.relative="fileData/../test";
        assert(s.transfer(bad).code==400);
        bad.relative="fileData/alice/.qx-internal";
        assert(s.transfer(bad).code==400);
        bad=u;bad.total=n+1;
        assert(s.transfer(bad).code==400);
        assert(s.transfer(u).offset==3);
        assert(s.status().active=="D:");
        assert(s.transfer(u).offset==3);
        assert(s.find(u.relative).empty());
        bad=u;bad.data="zzz";
        assert(s.transfer(bad).code==409);
        bad=u;bad.offset=2;
        assert(s.transfer(bad).code==409);
        bad.action=Action::finish;
        assert(s.transfer(bad).code==409);
    }
    Storage s(home,scan,space);
    s.start();
    u.action=Action::status;u.data={};
    assert(s.transfer(u).offset==3);
    auto other=u;other.accountKey=transfer::hash("bob");
    assert(s.transfer(other).offset==0);
    u.relative="fileData/alice/new-name.bin";
    u.action=Action::append;u.offset=3;u.data="def";
    b=reserve;
    assert(s.transfer(u).code==507);
    b=reserve*2;
    assert(s.transfer(u).offset==6);
    u.action=Action::finish;u.data={};u.offset=6;
    const auto result=s.transfer(u);
    assert(result.code==100 && s.find(u.relative)==result.file);
    assert(verifiedDigest(result.file)==u.digest && transfer::fileHash(result.file)==u.digest);
    assert(s.transfer(u).file==result.file);
    u.digest=transfer::hash("wrong");
    assert(s.transfer(u).code==409);
    u={"fileData/alice/bad",key,transfer::hash("test"),4,0,Action::append,"nope",false};
    assert(s.transfer(u).offset==4);
    u.action=Action::finish;
    assert(s.transfer(u).code==422 && s.find(u.relative).empty());
    u.action=Action::append;u.video=true;
    assert(s.transfer(u).offset==4);
    u.action=Action::finish;
    assert(s.transfer(u).code==415);
    u.video=false;u.action=Action::append;
    for(int i=0;i<5;++i) {
        u.digest=transfer::hash(std::to_string(i));
        assert(s.transfer(u).code==(i==4?429:100));
    }
    u.digest=transfer::hash("0");u.action=Action::cancel;
    assert(s.transfer(u).code==100);
    u.digest=transfer::hash("4");u.action=Action::append;
    assert(s.transfer(u).offset==4);
    for(auto& p:fs::recursive_directory_iterator(extra)) {
        if(p.path().extension()==".part") fs::last_write_time(p,fs::file_time_type::clock::now()-std::chrono::hours(25));
    }
    s.expireTransfers();u.action=Action::status;
    assert(s.transfer(u).offset==0);
    // Duplicate requests can conflict while in flight, but only one prefix
    // may ever be written and concurrent finishes publish one file.
    u={"fileData/alice/race",key,transfer::hash("race"),4,0,Action::append,"race",false};
    for(int phase=0;phase<2;++phase) {
        std::vector<std::future<Receipt>> jobs;
        for(int i=0;i<10;++i)
            jobs.push_back(std::async(std::launch::async,[&]{return s.transfer(u);}));
        int ok=0;
        for(auto& job:jobs) {
            auto r=job.get();
            if(r.code==100) {assert(r.offset==4);++ok;}
            else assert(r.code==429);
        }
        assert(ok>0);
        u.action=Action::finish;u.offset=4;u.data={};
    }
    assert(transfer::fileHash(s.find(u.relative))==u.digest);
    const std::string block(transfer::chunk,'x');
    transfer::Hash h;
    const auto bytes=std::getenv("QX_TEST_4G")?n:128*transfer::chunk;
    const auto chunks=bytes/transfer::chunk;
    for(int i=0;i<chunks;++i) h.add(block);
    std::string_view last(block.data(),bytes%block.size());
    if (!last.empty()) h.add(last);
    u={"fileData/alice/bench",key,h.finish(),bytes,0,Action::append,block,false};
    auto start=std::chrono::steady_clock::now();
    for(int i=0;i<chunks;++i) {
        auto r=s.transfer(u);assert(r.code==100 && r.offset==u.offset+block.size());
        u.offset=r.offset;
    }
    if (!last.empty()) {
        u.data=last;
        auto r=s.transfer(u); assert(r.code==100 && r.offset==bytes);
        u.offset=r.offset;
    }
    u.action=Action::finish;u.data={};
    auto bench=s.transfer(u);
    assert(bench.code==100 && fs::file_size(bench.file)==bytes && verifiedDigest(bench.file)==u.digest);
    std::cout<<(bytes>>20)<<" MiB write + verify (local only) "
        <<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<" s\n";
    std::cout<<"large transfer: OK\n";
}
CPP
${CXX:-c++} -std=c++17 -pthread -I. -I/opt/homebrew/include -L/opt/homebrew/lib MediaStorage.cpp "$tmp/test.cpp" -I"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/include" -L"${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}/lib" -lcrypto -ljsoncpp -o "$tmp/test"
cd "$tmp"
if [ -n "${QX_TEST_4G:-}" ]; then /usr/bin/time -l ./test; else ./test; fi
