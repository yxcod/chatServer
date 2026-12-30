#pragma once
#include "GameOpsModel.h"
#include "GameTrust.h"
#include "ThemePackStore.h"
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <map>
#include <algorithm>
#include <set>
#include <fstream>
#include <sstream>

namespace livegames {
namespace fs=std::filesystem;
inline void need(bool ok,int code=400){if(!ok)throw code;}
inline bool slug(const string& s){
    return s.size()<=40 && theme_packs::validPackId(s);
}
inline fs::path root(){
#ifdef _MSC_VER
    // Read the native Windows path without a code-page conversion.
    wchar_t* value = nullptr;
    if (_wdupenv_s(&value, nullptr, L"BIGCHAT_GAME_PACK_DIR") == 0 && value) {
        const std::unique_ptr<wchar_t, decltype(&std::free)> owned(value, &std::free);
        if (*value) return fs::path(owned.get());
    }
#else
    if(auto p=std::getenv("BIGCHAT_GAME_PACK_DIR");p && *p)return fs::u8path(p);
#endif
    return theme_packs::executableDir()/"game_packs";
}
inline string compact(const Value& v){
    Json::StreamWriterBuilder b;b["indentation"]="";b["emitUTF8"]=true;
    return Json::writeString(b,v);
}
inline Value parse(const string& text){
    Json::CharReaderBuilder b;b["rejectDupKeys"]=true;b["failIfExtra"]=true;b["stackLimit"]=32;
    Value v; string err;std::istringstream in(text);
    need(Json::parseFromStream(b,in,&v,&err));return v;
}
inline string hex(const unsigned char* buf,size_t n){
    const char* digits="0123456789abcdef";string result;
    for(size_t i=0;i<n;++i){result+=digits[buf[i]>>4];result+=digits[buf[i]&15];}
    return result;
}
inline string digest(const string& data){
    unsigned char buf[EVP_MAX_MD_SIZE];unsigned n=0;
    need(EVP_Digest(data.data(),data.size(),buf,&n,EVP_sha256(),nullptr)==1,500);
    return hex(buf,n);
}
inline void verify(const ReleaseModel& m){
    need(m.signature.size()==768 && m.signature.find_first_not_of("0123456789abcdef")==string::npos);
    std::vector<unsigned char> sig;
    for(size_t i=0;i<m.signature.size();i+=2)
        sig.push_back(static_cast<unsigned char>(std::stoi(m.signature.substr(i,2),nullptr,16)));
    std::unique_ptr<BIO,decltype(&BIO_free)> bio(BIO_new_mem_buf(publicKey,-1),BIO_free);
    need(bool(bio),500);
    std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> key(PEM_read_bio_PUBKEY(bio.get(),nullptr,nullptr,nullptr),EVP_PKEY_free);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    need(key && ctx && EVP_DigestVerifyInit(ctx.get(),nullptr,EVP_sha256(),nullptr,key.get())==1 &&
         EVP_DigestVerify(ctx.get(),sig.data(),sig.size(),reinterpret_cast<const unsigned char*>(m.manifest.data()),m.manifest.size())==1);
}
inline string bytes(const fs::path& p,size_t maxBytes){
    need(!fs::is_symlink(p) && fs::is_regular_file(p));
    auto n=fs::file_size(p);need(n>0 && n<=maxBytes);
    string s(static_cast<size_t>(n),' ');std::ifstream input(p,std::ios::binary);
    need(bool(input.read(s.data(),static_cast<std::streamsize>(n))));
    return s;
}
inline int num(const Value& v,int low,int high){
    need((v.type()==Json::intValue || v.type()==Json::uintValue) && v.isInt() && v.asInt()>=low && v.asInt()<=high);return v.asInt();
}
inline string title(const Value& v,size_t limit=60){
    need(v.isString() && !v.asString().empty() && v.asString().size()<=limit);
    for(unsigned char c:v.asString()) need(c>=32);
    return v.asString();
}
inline void color(const Value& v){
    auto s=title(v);need(s.size()==6 && s.find_first_not_of("0123456789abcdefABCDEF")==string::npos);
}
inline void array(const Value& v,unsigned low,unsigned high){
    need(v.isArray() && v.size()>=low && v.size()<=high);
}
inline void validateHunter(const Value& d){
    const auto &heroes=d["heroes"],&stages=d["stages"],&goods=d["goods"],&enemies=d["enemies"];
    const bool extended=stages.size()>10;
    if(extended)need(stages.size()==14 && enemies.size()>=17 && d["season"].asInt()==8 &&
                     d["companion"].asInt()==1 && d["minClient"].asInt()>=11);
    if(d["season"].asInt()==8){
        need(d["minClient"].asInt()>=8 && stages.size()>=7 && heroes.size()>=6 && goods.size()>=6);
        need(heroes[4]["sku"].asInt()==5 && !goods[4]["active"].asBool());
        const bool companion=d["companion"].asInt()==1;
        if(companion)need(d["minClient"].asInt()>=9 && stages.size()>=10);
        int last=180,required=0,index=0;
        for(auto& s:stages){
            num(s["slot"],0,6);title(s["material"],18);num(s["mechanic"],1,extended?14:(companion?10:7));
            if(companion){
                ++index;
                last=num(s["duration"],index<=7?last+5:last,index<=7?300:(index<=10?last:310));
                required=num(s["forge"],required,index<=3?0:30);
            }
        }
        need(stages[0]["difficulty"].asInt()*46>stages[2]["difficulty"].asInt()*19);
        need(stages[0]["pace"].asInt()*120<stages[2]["pace"].asInt()*148);
    }
    array(heroes,3,64);array(stages,3,100);array(goods,3,128);array(enemies,6,64);
    std::set<int> actors;
    int i=0;
    for(const auto& g:goods){
        ++i;num(g["id"],i,i);title(g["name"],24);num(g["price"],1,1000000);
        need(g["active"].isBool());
        auto k=title(g["kind"]);need(k=="hero"||k=="trail"||k=="supply");
        if(k=="supply"){
            need(extended && i>=12 && d["minClient"].asInt()>=12);
            color(g["tint"]);
            title(g["tag"],12);
            need(g["sub"]=="growth" || g["sub"]=="bundle");
            int gold=num(g["gold"],0,10000), parts=num(g["parts"],0,300), chips=num(g["chips"],0,100);
            need(gold+parts+chips>0);
        }
        if(k=="hero")actors.insert(i);
        if(i==3)need(k=="trail");
        if(i>3 && k=="trail")color(g["tint"]);
    }
    i=0;
    for(const auto& h:heroes){
        num(h["id"],i,i);int sku=num(h["sku"],0,goods.size());
        if(i<3)need(sku==i);
        if(i>0)need(actors.erase(sku)==1);
        title(h["name"],18);title(h["skill"],21);title(h["desc"],90);color(h["tint"]);
        for(auto key:{"health","rate","attack"})num(h[key],25,400);
        array(h["powers"],0,6);
        for(const auto& effect:h["powers"]){
            auto t=title(effect["type"]);
            need(t=="clone"||t=="shield"||t=="heal"||t=="seek"||t=="burst"||t=="freeze");
            num(effect["value"],1,t=="heal"||t=="shield"?100:16);
        }
        ++i;
    }
    need(actors.empty());
    i=0;
    for(const auto& e:enemies){
        num(e["id"],i,i);title(e["name"]);int model=num(e["model"],0,5);
        need(i<6?model==i:model!=3);
        for(auto key:{"health","speed","damage"})num(e[key],25,400);
        ++i;
    }
    i=0;
    for(const auto& s:stages){
        ++i;num(s["id"],i,i);title(s["name"],21);title(s["desc"],extended?96:64);title(s["boss"],30);color(s["tint"]);
        num(s["difficulty"],25,800);num(s["pace"],50,100);num(s["bonus"],0,extended?3000:2000);
        num(s["scene"],1,3);num(s["barrage"],0,16);need(num(s["reinforce"],0,enemies.size()-1)!=3);
        array(s["waves"],0,4);need(s["waves"].empty()||s["waves"].size()==4);
        for(const auto& wave:s["waves"]){
            array(wave,1,24);for(const auto& e:wave)need(num(e,0,enemies.size()-1)!=3);
        }
        for(auto key:{"picks","gates"}){
            unsigned n=string(key)=="picks"?3:8;
            array(s[key],n,n);int last=-7;
            for(const auto& t:s[key])last=num(t,last+8,168);
        }
    }
    array(d["events"],0,12);
    for(const auto& e:d["events"]){
        title(e["name"],90);need(e["active"].isBool() && e["start"].isUInt64() && e["end"].isUInt64() && e["start"].asUInt64()<e["end"].asUInt64());
    }
}
inline Value effective(const ReleaseModel& m){
    Value v=parse(m.manifest);
    if(m.game!="bug_hunter")return v;
    auto changes=parse(m.tuning);array(changes,0,240);
    static const std::map<string,std::set<string>> allowed={
        {"heroes",{"health","attack","rate"}},{"goods",{"price","active"}},
        {"stages",{"difficulty","pace","bonus","barrage","picks","gates","waves","reinforce","slot","mechanic"}},
        {"enemies",{"health","speed","damage"}},{"events",{"active","start","end","name"}}};
    for(const auto& c:changes){
        auto group=title(c["group"]),key=title(c["key"]);
        need(allowed.count(group) && allowed.at(group).count(key));
        int index=num(c["index"],0,int(v[group].size())-1);
        v[group][index][key]=c["value"];
    }
    validateHunter(v);return v;
}
inline fs::path directory(const string& game,const string& folder){
    need(slug(game)&&slug(folder));
    auto p=root()/game/folder;
    need(!fs::is_symlink(p.parent_path())&&!fs::is_symlink(p));
    return p;
}
inline ReleaseModel scan(const string& game,const string& folder){
    ReleaseModel m;m.game=game;m.folder=folder;
    auto dir=directory(game,folder);
    m.manifest=bytes(dir/"manifest.json",96*1024);m.signature=bytes(dir/"manifest.sig",768);
    verify(m);
    auto d=effective(m);
    need(d["game"]==game);title(d["title"]);title(d["label"]);
    num(d["version"],1,100000000);num(d["minClient"],1,100000);num(d["schema"],1,1);
    array(d["files"],0,64);std::set<string> files;
    size_t totalBytes=0;
    for(const auto& f:d["files"]){
        auto name=title(f["name"]);auto dot=name.rfind('.');
        need(dot!=string::npos && slug(name.substr(0,dot)) && files.insert(name).second);
        auto ext=name.substr(dot);need(ext==".look"||ext==".png");
        string data=bytes(dir/name,ext==".look"?4096:8*1024*1024);
        totalBytes+=data.size();need(totalBytes<=32*1024*1024);
        need(num(f["bytes"],1,8388608)==int(data.size()) && digest(data)==f["hash"].asString());
        if(ext==".look"){
            auto v=parse(data);
            for(auto key:{"coat","glow","hair","shine"})color(v[key]);
            num(v["ears"],0,1);num(v["halo"],0,1);num(v["facets"],0,8);
        }else{
            need(data.size()>24 && data.substr(1,3)=="PNG" && data.substr(12,4)=="IHDR");
            auto dim=[&](size_t offset){
                unsigned v=0;
                for(int i=0;i<4;++i)v=v*256+static_cast<unsigned char>(data[offset+i]);
                need(v>0 && v<=4096);
            };
            dim(16);dim(20);
        }
    }
    if(game=="bug_hunter"){
        for(auto& h:d["heroes"])if(h["look"]!="")need(files.count(h["look"].asString()) && fs::path(h["look"].asString()).extension()==".look");
        for(auto& s:d["stages"])if(s["cover"]!="")need(files.count(s["cover"].asString()) && fs::path(s["cover"].asString()).extension()==".png");
    }
    return m;
}
}
