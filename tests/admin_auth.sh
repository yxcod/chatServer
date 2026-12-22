#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
ssl=${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}
${CXX:-c++} -std=c++17 -I. -I"$ssl/include" -L"$ssl/lib" -x c++ - -lcrypto -o "$tmp/check" <<'CPP'
#include "AdminAuth.h"
#include "SafetyMode.h"
#include <cassert>
using namespace consoleapp;
int main(){
    const auto clock = SafetyChallenge::Clock::now();
    SafetyChallenge challenge{"ticket","session",clock};
    assert(!challenge.consume("session","ticket",clock+std::chrono::milliseconds(9999)));
    assert(!challenge.consume("other","ticket",clock+std::chrono::seconds(10)));
    assert(challenge.consume("session","ticket",clock+std::chrono::seconds(10)));
    assert(!challenge.consume("session","ticket",clock+std::chrono::seconds(11)));
    challenge={"ticket","session",clock};
    assert(!challenge.consume("session","ticket",clock+std::chrono::minutes(2)));
    SafetyGate gate;
    assert(gate.enter());
    assert(gate.close() && !gate.enter());
    gate.open();
    assert(gate.enter());
    // Public RFC 6238 SHA-1 test vectors truncated to six digits.
    std::string key="12345678901234567890";
    assert(totp(key,59/30)=="287082");
    assert(totp(key,1111111109/30)=="081804");
    assert(totp(key,20000000000ULL/30)=="353130");
    assert(randomSession().size()==64 && randomSession()!=randomSession());
    const auto t=day*20000+16*3600000;
    assert(midnight(t)==t && midnight(t-1)==t-day);
    assert(!passwordMatches(randomSession(),"",""));
}
CPP
"$tmp/check"
