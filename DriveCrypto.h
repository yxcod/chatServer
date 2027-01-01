#pragma once
#include "LargeTransfer.h"
#include <openssl/rand.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>

// QXD1. 64KiB divides both the 960KiB upload stride and 1MiB player stride.
// Each record is nonce | ciphertext | tag. Fresh nonces even after a retry.
namespace drive::sealed {
using std::string;
using std::string_view;
using transfer::Size;
constexpr Size block=65536, overhead=28;
inline Size physical(Size n){return n+((n+block-1)/block)*overhead;}
inline Size logical(Size n){
    auto tail=n%(block+overhead);
    if(tail && tail<=overhead)throw 409;
    return n/(block+overhead)*block+(tail?tail-overhead:0);
}
inline string random(int n){
    string b(n,0);
    if(RAND_bytes(reinterpret_cast<unsigned char*>(b.data()),n)!=1)throw 503;
    return b;
}
inline string hex(string_view src){
    string out;constexpr char d[]="0123456789abcdef";
    for(unsigned char c:src){out+=d[c>>4];out+=d[c&15];}
    return out;
}
inline string unhex(string_view s){
    if(s.size()%2||s.find_first_not_of("0123456789abcdef")!=string_view::npos) throw 400;
    auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
    string out;
    for(size_t i=0;i<s.size();i+=2)out+=char(digit(s[i])*16+digit(s[i+1]));
    return out;
}
inline string crypt(bool encrypt,string_view key,string_view src,const string& aad){
    if(key.size()!=32||src.size()>block+overhead||(!encrypt&&src.size()<overhead))throw 503;
    string nonce=encrypt?random(12):string(src.substr(0,12));
    string tag=encrypt?string(16,0):string(src.substr(src.size()-16));
    if(!encrypt)src=src.substr(12,src.size()-overhead);
    std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> c(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);
    auto bytes=[](string_view s){return reinterpret_cast<const unsigned char*>(s.data());};
    string out(src.size()+16,0);
    auto* p=reinterpret_cast<unsigned char*>(out.data());
    int n=0,last=0;
    if(!c||EVP_CipherInit_ex(c.get(),EVP_aes_256_gcm(),nullptr,bytes(key),bytes(nonce),encrypt)!=1||
       EVP_CipherUpdate(c.get(),nullptr,&n,bytes(aad),static_cast<int>(aad.size()))!=1||
       EVP_CipherUpdate(c.get(),p,&n,bytes(src),static_cast<int>(src.size()))!=1||
       (!encrypt&&EVP_CIPHER_CTX_ctrl(c.get(),EVP_CTRL_GCM_SET_TAG,16,tag.data())!=1)||
       EVP_CipherFinal_ex(c.get(),p+n,&last)!=1||
       (encrypt&&EVP_CIPHER_CTX_ctrl(c.get(),EVP_CTRL_GCM_GET_TAG,16,tag.data())!=1))throw 503;
    out.resize(n+last);
    return encrypt?nonce+out+tag:out;
}
// Secret provided by deployment outside the database and media volumes.
// Never generate a replacement automatically on restart.
inline const string& master(){
    static const string root=[](){
#ifdef _MSC_VER
        // Keep Windows key-file paths in their native wide-character encoding.
        wchar_t* raw = nullptr;
        if (_wdupenv_s(&raw, nullptr, L"QX_DRIVE_KEY_FILE") != 0 || !raw) throw 503;
        const std::unique_ptr<wchar_t, decltype(&std::free)> owned(raw, &std::free);
        const std::filesystem::path path(owned.get());
#else
        const char* raw = std::getenv("QX_DRIVE_KEY_FILE");
        if (!raw) throw 503;
        const std::filesystem::path path(raw);
#endif
        string s;
        if(path.empty()||!std::getline(std::ifstream(path),s)||!transfer::digestValid(s))throw 503;
        return unhex(s);
    }();
    return root;
}
inline string wrap(const string& id,const string& key){return "s"+hex(crypt(true,master(),key,"wrap:"+id));}
inline string unwrap(const string& id,const string& box){
    if(box.size()!=121||box.front()!='s')throw 503;
    return crypt(false,master(),unhex(box.substr(1)),"wrap:"+id);
}
inline string aad(Size total,Size pos){return "QXD1:"+std::to_string(total)+":"+std::to_string(pos/block);}
inline string encode(const string& key,Size total,Size pos,string_view src){
    if(pos%block||pos+src.size()>total||(src.size()%block&&pos+src.size()!=total))throw 400;
    string result;
    while(!src.empty()){
        auto piece=src.substr(0,block);
        result+=crypt(true,key,piece,aad(total,pos));
        pos+=piece.size();src.remove_prefix(piece.size());
    }
    return result;
}
class Reader {
    std::ifstream file;
    string key,cache;
    Size total,index=~Size(0);
public:
    Reader(const std::filesystem::path& p,const string& k,Size size,Size original=0):file(p,std::ios::binary),key(k),total(original?original:size){
        if(!file||std::filesystem::file_size(p)!=physical(size))throw 503;
    }
    string read(Size start,Size len){
        if(start>total||len>total-start)throw 416;
        string out;
        while(len){
            auto base=start-start%block;
            if(index!=base){
                file.seekg(static_cast<std::streamoff>(physical(base)));
                string record((std::min)(block,total-base)+overhead,0);
                if(!file.read(record.data(),static_cast<std::streamsize>(record.size())))throw 503;
                cache=crypt(false,key,record,aad(total,base));index=base;
            }
            const auto n=(std::min)(len,block-start%block);
            out.append(cache,start%block,n);start+=n;len-=n;
        }
        return out;
    }
    string digest(){
        transfer::Hash h;
        for(Size i=0;i<total;i+=block)h.add(read(i,(std::min)(block,total-i)));
        return h.finish();
    }
};
}
