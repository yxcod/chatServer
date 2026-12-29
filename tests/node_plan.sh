#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++17 -I. -I/opt/homebrew/include -I/usr/include/jsoncpp -L/opt/homebrew/lib \
 -x c++ - -ljsoncpp -o "$tmp/test" <<'CPP'
#include "NodePlan.h"
#include <cassert>
#include <iostream>
#include <sstream>
using namespace cluster;
int main() {
    assert(plan.core && plan.media && plan.game && plan.local.address()=="0.0.0.0:5555");
    std::ifstream single("deploy/nodes.json");
    auto one=parse(single,"main");
    assert(one.core && one.media && one.game && !one.splitGame() && !one.splitMedia());
    std::ifstream two("deploy/nodes.media.json");
    auto second=parse(two,"storage");
    assert(!second.core && second.media && !second.game);
    Json::Value v;
    std::ifstream config("deploy/nodes.split.json");
    config>>v;
    auto read=[](const Json::Value& j,const std::string& id) {
        std::istringstream stream(j.toStyledString());
        return parse(stream,id);
    };
    auto core=read(v,"main"), media=read(v,"storage"), game=read(v,"arena");
    assert(core.core && !core.media && !core.game);
    assert(!media.core && media.media && !media.game);
    assert(!game.core && !game.media && game.game);
    for (const auto& p:{core,media,game}) {
        assert(p.serves("/hello") && !p.serves(gamePath) && !p.serves(privatePath));
        for (auto path:mediaPaths) assert(p.serves(path)==p.media);
        for (auto path:{"/api/chat","/api/game","/api/user/login","/api/admin/v1","/api/plan"})
            assert(p.serves(path)==p.core);
    }
    assert(core.caddy().find("reverse_proxy @qxMedia 10.80.0.2:5555")!=std::string::npos);
    assert(core.caddy().find("10.80.0.3")==std::string::npos);
    auto reject=[&](Json::Value j,const char* node="main"){
        try { read(j,node); assert(false); } catch (const std::exception&) {}
    };
    reject(v,"wrong");
    auto bad=v; bad["database"]="127.0.0.1"; reject(bad);
    bad=v; bad["nodes"]["storage"]=bad["nodes"]["main"]; reject(bad);
    bad=v; bad["nodes"]["main"]["port"]=5556; reject(bad);
    bad=v; bad["mediaMounts"][0]="relative"; reject(bad);
    bad=v; bad["nodes"]["arena"]["ip"]="8.8.8.8"; reject(bad);
    bad=v; bad.removeMember("core"); reject(bad);
    bad=v; bad["unexpected"]=true; reject(bad);
    v["game"]="main"; v["nodes"].removeMember("arena");
    assert(read(v,"main").game && !read(v,"main").media);
    v["game"]="storage";
    assert(read(v,"storage").game && read(v,"storage").media);
    v["media"]="main";
    assert(!read(v,"main").splitMedia() && read(v,"main").splitGame());
    std::cout<<"node plan, invalid configs and route ownership OK\n";
}
CPP
"$tmp/test"
