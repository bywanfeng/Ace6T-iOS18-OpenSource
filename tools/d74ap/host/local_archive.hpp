#pragma once
#include "root.hpp"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <random>
#include <string>

namespace zr {
class FD {
    int fd;
public:
    explicit FD(int n) : fd(n) { check(fd>=0,"open failed"); }
    FD(const FD&)=delete;
    FD &operator=(const FD&)=delete;
    ~FD(){if(fd>=0)::close(fd);}
    int get()const{return fd;}
};
inline void checkLocal(int fd){
    struct statfs s{};
    check(fstatfs(fd,&s)==0 && (s.f_flags&MNT_LOCAL) &&
          (!strcmp(s.f_fstypename,"apfs") || !strcmp(s.f_fstypename,"hfs")),
          "only a local APFS or HFS+ directory is permitted");
}
inline void plainInput(int parent,const char *name){
    struct stat st{};
    check(!strchr(name,'/') && fstatat(parent,name,&st,AT_SYMLINK_NOFOLLOW)==0 &&
          S_ISREG(st.st_mode),"regular input file required");
}
inline size_t fileBytes(int fd) {
    struct stat st{};
    check(fstat(fd,&st)==0 && S_ISREG(st.st_mode) && st.st_size>=0, "regular file required");
    checkLocal(fd);
    return size_t(st.st_size);
}
inline Bytes readPlain(int parent,const char* name,size_t expected) {
    plainInput(parent,name);
    FD file(openat(parent,name,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));
    check(fileBytes(file.get())==expected,"wrong file length");
    Bytes data(expected);
    for(size_t i=0;i<expected;){
        ssize_t n=read(file.get(),data.data()+i,expected-i);
        check(n>0,"short regular file");i+=size_t(n);
    }
    return data;
}
struct Mapped {
    const uint8_t *ptr=nullptr;
    size_t length=0;
    Mapped(const Mapped&)=delete;
    Mapped &operator=(const Mapped&)=delete;
    Mapped(Mapped&&o) noexcept : ptr(o.ptr),length(o.length){o.ptr=nullptr;}
    explicit Mapped(int parent) {
        plainInput(parent,"root.zst");
        FD fd(openat(parent,"root.zst",O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));
        length=fileBytes(fd.get());
        check(length>0 && length<=maxVolume+(1ULL<<30),"archive size invalid");
        void *v=mmap(nullptr,length,PROT_READ,MAP_PRIVATE,fd.get(),0);
        check(v!=MAP_FAILED,"mmap failed");ptr=static_cast<const uint8_t*>(v);
    }
    ~Mapped(){if(ptr)munmap(const_cast<uint8_t*>(ptr),length);}
    const uint8_t *data()const{return ptr;}
    size_t size()const{return length;}
};
struct Hasher {
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(),EVP_MD_CTX_free};
    Hasher(){check(ctx && EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"hash init");}
    void add(const uint8_t *p,size_t n){check(EVP_DigestUpdate(ctx.get(),p,n)==1,"hash update");}
    Digest finish(){unsigned n=0;Digest d{};check(EVP_DigestFinal_ex(ctx.get(),d.data(),&n)==1&&n==32,"digest");return d;}
};
struct Probe {
    uint64_t packed, policy, frames, randomReads, checkedBytes;
};
inline Probe readBack(int dir,const Policy &policy,bool scanAll,const Bytes &header) {
    checkLocal(dir);
    const size_t n=544+32*((policy.bytes+4095)/4096);
    Mapped archive(dir);
    auto packed=archive.size();
    auto table=readPlain(dir,"root.vroot",n);
    check(header.size()==544 && !memcmp(header.data(),table.data(),544),"wrong signed header");
    BasicRoot<Mapped> disk(std::move(archive),std::move(table),policy);
    Bytes dest(chunk);
    uint64_t scanned=0;
    if(scanAll){
        Hasher full;
        while(scanned<policy.bytes){
            size_t length=std::min<uint64_t>(chunk,policy.bytes-scanned);
            auto r=disk.io(false,scanned/512,length/512,dest.data(),dest.size());
            check(r.status==kIOReturnSuccess && r.done==length,"decompressed page verification failed");
            full.add(dest.data(),length);
            scanned+=length;
        }
        check(full.finish()==policy.image,"full readback SHA mismatch");
    }
    auto sectors=policy.bytes/512;
    std::mt19937_64 gen(0x22'100);
    for(unsigned i=0;i<2048;++i) {
        const uint64_t at=i==0?0:i==1?sectors-1:i==2 && sectors>255?255:
            i==3 && sectors>(1ULL<<23)?(1ULL<<23)-1:gen()%sectors;
        const uint64_t count=std::min<uint64_t>(sectors-at,i<4?9:1+gen()%127);
        auto r=disk.io(false,at,count,dest.data(),dest.size());
        check(r.status==kIOReturnSuccess && r.done==count*512,"random read failed");
    }
    check(disk.io(false,sectors-1,2,dest.data(),dest.size()).status==kIOReturnBadArgument &&
          disk.io(true,0,1,dest.data(),dest.size()).status==kIOReturnNotWritable,"read-only bounds failed");
    return {packed,n,disk.decodeCount(),2048,scanned};
}
#ifndef READER_ONLY
struct LocalFolder {
    char name[32]="RAM-XXXXXX";
    int fd=-1;
    bool keep=false;
    LocalFolder(const LocalFolder&)=delete;
    LocalFolder &operator=(const LocalFolder&)=delete;
    LocalFolder() {
        FD here(open(".",O_RDONLY|O_DIRECTORY|O_CLOEXEC));
        checkLocal(here.get());
        check(mkdtemp(name)!=nullptr,"private output directory failed");
        fd=openat(here.get(),name,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if(fd<0){rmdir(name);throw std::runtime_error("output directory open failed");}
    }
    ~LocalFolder(){
        if(!keep){unlinkat(fd,"root.zst",0);unlinkat(fd,"root.vroot",0);}
        close(fd);
        if(!keep) rmdir(name);
    }
};
class NewFile {
    FD fd;
public:
    NewFile(const LocalFolder &d,const char *name)
       :fd(openat(d.fd,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600)) {
        check(fileBytes(fd.get())==0,"new file required");
    }
    void put(const uint8_t *p,size_t n){
        while(n){
            ssize_t z=write(fd.get(),p,n);
            check(z>0,"host write failed");n-=size_t(z);p+=z;
        }
    }
    void seal(){check(fchmod(fd.get(),0400)==0 && fsync(fd.get())==0,"host file seal failed");}
};
#endif
}
