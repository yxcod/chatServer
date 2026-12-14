#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++17 -pthread -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
 GameUdpService.cpp -x c++ - -ljsoncpp -lcrypto -o "$tmp/test" <<'CPP'
#include "GameUdpService.h"
#include "GameRoomService.h"
#include <atomic>
#include <cassert>
#include <iostream>
std::atomic<int> inputs{0};
bool arenaInput(const std::string& user,const Json::Value& q,bool fast) {
    assert(fast && user=="a" && q["roomId"]=="room" && q["seq"].asInt()>=1 && q["at"]==3 && q["keys"]==8);
    ++inputs;
    return true;
}
int main() {
    std::string grant, op;
    std::cin >> grant;
    std::cout << gameudp::open("a","room",grant) << std::endl;
    while (std::cin >> op) {
        if (op=="close") gameudp::revoke("a");
        if (op=="count") std::cout << inputs << std::endl;
        else std::cout << gameudp::frame("a",op,"frame") << std::endl;
    }
}
CPP
python3 - "$tmp/test" <<'PY'
import hashlib,hmac,secrets,socket,struct,subprocess,sys,os,time
def udp():
    s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    s.bind(('127.0.0.1',0))
    s.settimeout(.2)
    return s
s=udp()
port=s.getsockname()[1]
grant=secrets.token_hex(20)
def launch():
    p=subprocess.Popen([sys.argv[1]],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True,
        env={**os.environ,'CHATSERVER_GAME_UDP_PORT':str(port)})
    return p
def ask(op):
    print(op,file=p.stdin,flush=True)
    return int(p.stdout.readline())
p=launch()
assert ask(grant)==0 # port occupied, reliable stream remains available
p.stdin.close()
assert p.wait()==0
s.close()
s=udp()
p=launch()
assert ask(grant)==port
addr=('127.0.0.1',port)
def mac(k,b):return hmac.new(k,b,hashlib.sha256).digest()[:16]
id=mac(grant.encode(),b'game-udp-v1/id/room')
key=mac(grant.encode(),b'game-udp-v1/key/room')
def send(i,body,bad=False):
    buf=id+struct.pack('!I',i)+body
    s.sendto(buf+mac(b'x' if bad else key,buf),addr)
def read():
    buf=s.recv(1400)
    assert buf[:16]==id and mac(key,buf[:-16])==buf[-16:]
    return buf[20:-16]
def silence():
    try:read()
    except socket.timeout:return
    raise AssertionError('unexpected datagram')
ping=b'P'+bytes(9)
send(1,ping,True)
silence()
send(1,ping)
cookie=read()[5:]
assert len(cookie)==8 and not ask('room')
send(2,b'P'+cookie+bytes(1))
assert read()[5:]==cookie
assert not ask('other') and not ask('room') and read()==b'Fframe'
send(3,b'P'+cookie+b'\1')
read()
ask('room')
assert read()==b'Fframe'
assert ask('room') and read()==b'Fframe'
for i in [4,4,3]:send(i,b'I'+struct.pack('!III',1,3,8))
# Input 6 overtakes probe 5. Both are authentic, duplicates must stay inert.
send(6,b'I'+struct.pack('!III',1,3,8))
send(5,b'P'+cookie+bytes(1))
assert read()==b'A'+struct.pack('!I',5)+cookie
assert ask('count')==2
batch=b'I'+b''.join(struct.pack('!III',seq,3,8) for seq in [1,2,3])
send(7,batch,True)
send(8,batch[:-12]+batch[1:13]) # invalid suffix, reject whole batch
send(9,batch)
send(9,batch)
send(5,b'P'+cookie+bytes(1))
silence()
assert ask('count')==5
s.close()
s=udp()
send(10,b'P'+cookie+b'\1')
assert read()[5:]!=cookie and not ask('room')
ask('close')
send(11,ping)
silence()
p.stdin.close()
assert p.wait()==0
print('UDP handshake, HMAC, replay, fallback, seat isolation, NAT rebind and revocation passed')
PY
