#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
ssl=${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -I"$ssl/include" \
 -L/opt/homebrew/lib -L"$ssl/lib" GameTurnService.cpp -x c++ - -ljsoncpp -lcrypto -o "$tmp/check" <<'CPP'
#include "GameTurnService.h"
#include <cassert>
#include <iostream>
bool canUseGameRelay(const std::string& user, const std::string& room) {
    return user == "member" && room == "active";
}
int main() {
    assert(gameTurnConfig(false, true, "member", "active").isNull());
    assert(gameTurnConfig(true, false, "member", "active").isNull());
    assert(gameTurnConfig(true, true, "other", "active").isNull());
    assert(gameTurnConfig(true, true, "member", "ended").isNull());
    std::cout << gameTurnConfig(true, true, "member", "active");
}
CPP
python3 - "$tmp/check" <<'PY'
import base64,hashlib,hmac,json,os,secrets,subprocess,sys,time
key=secrets.token_hex(32)
def run(host='relay.example.org',secret=key):
    env=dict(os.environ,CHATSERVER_TURN_HOST=host,CHATSERVER_TURN_SECRET=secret)
    return json.loads(subprocess.check_output([sys.argv[1]],env=env))
assert run(secret='') is None and run(secret='a'*32) is None
assert run(host='') is None and run(host='evil/path') is None
a=run()
assert a['host']=='relay.example.org' and a['ttl']==900
assert a['username']!=run()['username']
assert abs(int(a['username'].split(':')[0])-time.time()-900)<5
assert 'member' not in a['username'] and key not in str(a)
assert base64.b64encode(hmac.digest(key.encode(),a['username'].encode(),'sha1')).decode()==a['credential']
print('TURN REST signature, expiry, privacy and eligibility passed')
PY
