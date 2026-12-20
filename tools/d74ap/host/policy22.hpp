#pragma once
#include <string>
extern "C" int vr_host_open_header(const uint8_t*,size_t,const uint8_t*,uint64_t,vr_view*);
static std::string hex(const uint8_t *p,size_t n) {
    std::string result;
    for(size_t i=0;i<n;++i){char b[3];snprintf(b,3,"%02x",p[i]);result+=b;}
    return result;
}
static std::string digest(const Bytes &input){
    uint8_t tmp[32]; unsigned n=0;
    check(EVP_Digest(input.data(),input.size(),tmp,&n,EVP_sha256(),nullptr)==1&&n==32,"digest");
    return hex(tmp,32);
}
struct Reference {
    const char *name,*header,*image,*uuid;
    uint64_t bytes;
};
