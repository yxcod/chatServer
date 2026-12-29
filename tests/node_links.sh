#!/bin/sh
# Real Drogon 1.9.11 sockets. No production data, credentials or SQL.
set -eu
cd "$(dirname "$0")/.."
: "${DROGON_PREFIX:?Install Drogon with Trantor and set DROGON_PREFIX}"
tmp=$(mktemp -d)
trap 'kill ${pids:-} 2>/dev/null || true; rm -rf "$tmp"' EXIT
cat > "$tmp/server.cpp" <<'CPP'
#include "NodeLinks.h"
#include "NodePlan.h"
#include "AdminDao.h"
#include "GameRoomService.h"
#include <drogon/WebSocketController.h>
using namespace drogon;
std::shared_ptr<void> consoleapp::AdminDao::mediaLease() { return {}; }
bool cluster::checkPrivate(const std::string& user,const std::string&,const std::string&,int) {
    return user=="member";
}
WebSocketConnectionPtr fixture;
void cluster::deliver(const std::unordered_set<std::string>& ids,const Json::Value& event) {
    if (fixture && ids.count("alice")) fixture->send(event.toStyledString());
}
void cluster::runGame(const std::string& actor,const Json::Value& body,
                      const std::function<void(const Json::Value&)>& reply) {
    auto r=handleGameRoom(actor,body,[]{return "room1";});
    reply(r.reply);
    gamePush(r.recipients,r.update);
}
class Fixture : public WebSocketController<Fixture> {
public:
    WS_PATH_LIST_BEGIN
        WS_PATH_ADD("/api/chat");
    WS_PATH_LIST_END
    void handleNewConnection(const HttpRequestPtr&,const WebSocketConnectionPtr& c) override { fixture=c; }
    void handleConnectionClosed(const WebSocketConnectionPtr&) override {}
    void handleNewMessage(const WebSocketConnectionPtr& c, std::string&&,const WebSocketMessageType&) override {
        Json::Value body;
        body["type"]="gameRoom"; body["op"]="create"; body["game"]="gomoku"; body["requestId"]="r";
        cluster::gameRequest(c,"alice",body);
    }
};
int main() {
    cluster::load();
    cluster::prepare();
    app().addListener("127.0.0.1",cluster::plan.local.port);
    cluster::installLinks();
    app().registerHandler("/api/transfer",[](const HttpRequestPtr& req,AdviceCallback&& cb){
        Json::Value check;
        check["actor"]=req->getParameter("actor"); check["kind"]=2;
        cluster::verifyPrivate(check,cb,[cb]{ cb(HttpResponse::newHttpResponse()); });
    });
    app().run();
}
CPP
${CXX:-c++} -std=c++17 -I. -I"$DROGON_PREFIX/include" -I/opt/homebrew/include -I/usr/include/jsoncpp \
    -L"$DROGON_PREFIX/lib" -L/opt/homebrew/lib NodeLinks.cpp "$tmp/server.cpp" \
    GameRoomService.cpp Arena.cpp XiangqiRules.cpp Mahjong.cpp \
    -ldrogon -ltrantor -ljsoncpp -lssl -lcrypto -lz -lbrotlidec -lbrotlienc -lpthread ${EXTRA_LIBS:-} -o "$tmp/server"
export CHATSERVER_TOPOLOGY="$tmp/nodes.json"
export CHATSERVER_GAME_KEY=$(openssl rand -hex 32) CHATSERVER_MEDIA_KEY=$(openssl rand -hex 32)
cat > "$tmp/nodes.json" <<JSON
{"version":1,"nodes":{"a":{"ip":"127.0.0.1","port":46181},"b":{"ip":"127.0.0.1","port":46182},"c":{"ip":"127.0.0.1","port":46183}},
 "core":"a","media":"b","game":"c","database":"127.0.0.1","mediaMounts":["$tmp"]}
JSON
cd "$tmp"
for n in c b a; do
 CHATSERVER_NODE=$n ./server >"$n.log" 2>&1 &
 if test "$n" = c; then export GAME_PID=$!; fi
 pids="$! ${pids:-}"
 sleep .25
 kill -0 $! || { cat "$n.log"; exit 1; }
done
python3 - <<'PY'
import base64, http.client, json, os, socket, signal, time
def status(node,path,expected):
    c=http.client.HTTPConnection('127.0.0.1',46180+node,timeout=4)
    c.request('GET',path)
    r=c.getresponse()
    assert r.status==expected,(path,r.status)
    c.close()
status(1,'/_bigchat/private-v1',404)
status(3,'/_bigchat/game-v1',404)
status(1,'/api/transfer',404)
status(3,'/api/transfer',404)
status(2,'/api/transfer?actor=member',200)
status(2,'/api/transfer?actor=other',403)
def connect(node,path,expected):
    s=socket.create_connection(('127.0.0.1',46180+node),timeout=4)
    key=base64.b64encode(os.urandom(16)).decode()
    s.sendall(f'GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{46180+node}\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {key}\r\n\r\n'.encode())
    stream=s.makefile('rb')
    assert stream.readline().split()[1]==expected
    while stream.readline().strip(): pass
    return s,stream
connect(3,'/_bigchat/game-v1',b'404')[0].close()
connect(2,'/api/chat',b'404')[0].close()
s,stream=connect(1,'/api/chat',b'101')
s.sendall(b'\x81\x81abcdx')
def read():
    op,size=stream.read(2)
    assert op==129 and size<=126
    if size==126: size=int.from_bytes(stream.read(2),'big')
    return json.loads(stream.read(size))
reply=read()
assert reply['requestId']=='r' and reply['room']['roomId']=='room1',reply
event=read()
assert event['type']=='gameUpdate' and event['room']==reply['room']
os.kill(int(os.environ['GAME_PID']),signal.SIGTERM)
time.sleep(.6)
s.sendall(b'\x81\x81abcdx')
assert read()['error']=='server_busy'
status(2,'/api/transfer?actor=member',200)
print('3 nodes: disconnected game fails closed,  role isolation, private ACL callback, game reply and broadcast OK')
PY
