#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
ssl=${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}
${CXX:-c++} -std=c++17 -pthread -I. -I"$ssl/include" -L"$ssl/lib" -x c++ - -lcrypto -o "$tmp/check" <<'CPP'
#include "PasswordRecovery.h"
#include <atomic>
#include <cassert>
#include <thread>
using Store = PasswordRecovery;
using namespace std::chrono_literals;
int main() {
    Store store;
    auto t = Store::Clock::now();
    for (int i = 0; i < 30; ++i) assert(store.allow("test",t));
    assert(!store.allow("test",t) && store.allow("other",t) && store.allow("test",t+60s));
    assert(store.consume("user","digest","",t)==Store::expired);
    assert(store.issue("user","digest",t)==Store::ok);
    const auto row = store.list(t).at(0);
    const auto id = std::to_string(row.serial);
    const auto code = store.reveal("user",id,t);
    assert(code.size()==4 && code.find_first_not_of("0123456789")==std::string::npos);
    assert(store.reveal("other",id,t).empty() && store.reveal("user","0",t).empty());
    assert(store.consume("other","digest",code,t)==Store::expired);
    assert(store.consume("user","changed",code,t)==Store::expired);
    assert(store.issue("user","digest",t+899s)==Store::ok);
    assert(store.reveal("user",id,t+899s)==code);
    assert(store.consume("user","digest",code,t+900s)==Store::expired);
    assert(store.reveal("user",id,t+900s).empty() && store.list(t+900s).empty());
    t+=900s;
    assert(store.issue("user","digest",t)==Store::ok);
    assert(store.reveal("user",id,t).empty());
    auto current = store.reveal("user",std::to_string(store.list(t).front().serial),t);
    auto wrong = current;
    wrong[0] = current[0]=='0' ? '1' : '0';
    for (int i=0; i<4; ++i) {
        assert(store.consume("user","digest",wrong,t)==Store::invalid);
        assert(store.issue("user","digest",t)==Store::ok);
    }
    assert(store.consume("user","digest",wrong,t)==Store::locked);
    assert(store.issue("user","digest",t)==Store::locked && store.list(t).empty());
    assert(store.consume("user","digest",current,t)==Store::locked);
    t+=900s;
    assert(store.issue("user","digest",t)==Store::ok);
    current=store.reveal("user",std::to_string(store.list(t).front().serial),t);
    std::atomic<int> successes{0};
    auto redeem=[&] { if(store.consume("user","digest",current,t)==Store::ok) ++successes; };
    std::thread a(redeem), b(redeem);
    a.join(); b.join();
    assert(successes==1 && store.list(t).empty());
    store.issue("user","digest",t);
    store.cancel("user");
    assert(store.list(t).empty());
}
CPP
"$tmp/check"
