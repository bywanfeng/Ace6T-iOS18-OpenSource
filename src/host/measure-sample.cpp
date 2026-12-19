// Stratified frame sample, local file reads only. No new archives.
#include "seekable.hpp"
#include <random>
#include <fcntl.h>
#include <unistd.h>
#include <cassert>
#include <sys/stat.h>
#include <chrono>
int main(int argc,char **argv){
    assert(argc==4);
    int fd=open(argv[2],O_RDONLY|O_NOFOLLOW);
    struct stat st{};
    assert(fd>=0 && fstat(fd,&st)==0 && S_ISREG(st.st_mode));
    const int level=std::atoi(argv[3]);
    std::mt19937_64 rng(8845);
    zr::Packer pack(level);
    zr::Bytes raw(zr::chunk);
    auto begin=std::chrono::steady_clock::now();
    const size_t samples=640;
    const auto frames=st.st_size/zr::chunk;
    uint64_t total=0;
    auto sink=[&](const uint8_t *,size_t n){total+=n;};
    for(size_t i=0;i<samples;i++){
        auto a=i*frames/samples,b=(i+1)*frames/samples;
        auto frame=a+rng()%(b-a);
        assert(pread(fd,raw.data(),raw.size(),frame*zr::chunk)==(ssize_t)raw.size());
        pack.push(raw.data(),raw.size(),sink);
    }
    auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
    printf("{\"volume\":\"%s\",\"zstd\":\"%s\",\"level\":%d,\"frames\":%zu,\"raw\":%zu,\"packed\":%llu,\"seconds\":%.3f}\n",argv[1],ZSTD_versionString(),level,samples,zr::chunk*samples,(unsigned long long)total,elapsed);
    close(fd);
}
