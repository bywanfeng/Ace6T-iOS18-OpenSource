// Host-only packer and readback. File names are fixed within a private new
// directory. A failure removes the partial pair. No system or device writes.
#include "local_archive.hpp"
using namespace zr;
#include "policy22.hpp"
static void report(const Reference &r,const Policy &p,const Probe &z,const char *leaf,int level){
    const uint64_t offsets=8*(1+(r.bytes+chunk-1)/chunk);
    printf("{\"name\":\"%s\",\"directory\":\"%s\",\"level_requested\":%d,"
           "\"sha256\":\"%s\",\"archive_sha256\":\"%s\",\"raw_bytes\":%llu,\"packed_bytes\":%llu,"
           "\"policy_bytes\":%llu,\"offsets_bytes\":%llu,\"resident_before_buffers\":%llu,"
           "\"signed_table_matches\":true,\"random_reads_including_edges\":%llu,"
           "\"frame_decodes\":%llu,\"sequential_readback_bytes\":%llu}\n",
           r.name,leaf,level,r.image,hex(p.encoded.data(),32).c_str(),(unsigned long long)p.bytes,
           (unsigned long long)z.packed,(unsigned long long)z.policy,(unsigned long long)offsets,
           (unsigned long long)(z.packed+z.policy+offsets),(unsigned long long)z.randomReads,
           (unsigned long long)z.frames,(unsigned long long)z.checkedBytes);
}
#ifndef READER_ONLY
static void packVolume(const Reference &r,Policy p, Bytes manifest, int level) {
    struct stat st{};
    check(fstat(STDIN_FILENO,&st)==0 && (S_ISREG(st.st_mode) || S_ISFIFO(st.st_mode)),
          "stdin must be a pipe or a regular image file");
    if(S_ISREG(st.st_mode)) check(fileBytes(STDIN_FILENO)==p.bytes,"wrong input image size");
    Packer packer(level);Bytes b(chunk);
    manifest.resize(544+32*(p.bytes/4096));
    LocalFolder d;
    Hasher raw,compressed;
    {
        NewFile z(d,"root.zst");
        auto sink=[&](const uint8_t *buf,size_t n){compressed.add(buf,n);z.put(buf,n);};
        for(uint64_t at=0;at<p.bytes;at+=chunk){
            size_t bytes=std::min<uint64_t>(chunk,p.bytes-at);
            check(fread(b.data(),1,bytes,stdin)==bytes,"short input");
            raw.add(b.data(),bytes);
            for(size_t j=0;j<bytes;j+=4096)
                memcpy(manifest.data()+544+((at+j)/4096)*32,sha(b.data()+j,4096).data(),32);
            packer.push(b.data(),bytes,sink);
        }
        check(getchar()==EOF && feof(stdin) && !ferror(stdin),"excess bytes or failed stdin");
        packer.finish(sink);
        p.encoded=compressed.finish();
        check(raw.finish()==p.image,"raw image SHA mismatch");
        vr_view v{};
        check(vr_host_open(manifest.data(),manifest.size(),p.anchor.data(),1,&v)==VR_OK,
              "signed table mismatch");
        NewFile a(d,"root.vroot");a.put(manifest.data(),manifest.size());
        a.seal();z.seal();
    }
    const Bytes header(manifest.begin(),manifest.begin()+544);
    Bytes().swap(manifest);
    auto result=readBack(d.fd,p,true,header);
    d.keep=true;
    report(r,p,result,d.name,level);
}
#else
static Digest parseDigest(const std::string &h) {
    check(h.size()==64,"expected 64 lower-case hex chars");Digest result{};
    const std::string hexChars="0123456789abcdef";
    for(unsigned i=0;i<32;++i) {
        size_t a=hexChars.find(h[2*i]),b=hexChars.find(h[2*i+1]);
        check(a<16 && b<16,"invalid SHA256");
        result[i]=uint8_t(a*16+b);
    }
    return result;
}
#endif
int main(int argc,char**argv) try {
#ifndef READER_ONLY
    check(argc==3 || argc==4,"usage: pack22 POLICY_DIR OS|SystemOS [level] < raw_image");
#else
    check(argc==5,"usage: read22 POLICY_DIR OS|SystemOS RAM-XXXXXX ARCHIVE_SHA256");
#endif
    const auto *r=!strcmp(argv[2],"OS")?&refs[0]:!strcmp(argv[2],"SystemOS")?&refs[1]:nullptr;
    check(r!=nullptr,"unknown volume");
    FD base(open(argv[1],O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    checkLocal(base.get());
    FD child(openat(base.get(),r->name,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    checkLocal(child.get());
    auto key=readPlain(child.get(),"trusted-key.bin",VR_KEY_BYTES);
    auto manifest=readPlain(child.get(),"manifest.header.bin",544);
    check(digest(key)=="@ANCHOR@" &&
          digest(manifest)==r->header,"unexpected key or header");
    vr_view v{};
    check(vr_host_open_header(manifest.data(),manifest.size(),key.data(),1,&v)==VR_OK &&
          v.generation==1 && v.image_bytes==r->bytes && v.image_bytes%4096==0 &&
          hex(v.volume_uuid,16)==r->uuid && hex(v.image_sha256,32)==r->image,"wrong volume");
    Policy p{};p.minimumGeneration=1;p.bytes=r->bytes;
    memcpy(p.anchor.data(),key.data(),key.size());
    memcpy(p.image.data(),v.image_sha256,32);memcpy(p.uuid.data(),v.volume_uuid,16);
#ifndef READER_ONLY
    const std::string arg=argc==4?argv[3]:"3";int level=std::stoi(arg);
    check(std::to_string(level)==arg,"invalid compression level");
    packVolume(*r,p,std::move(manifest),level);
#else
    std::string leaf=argv[3];
    check(leaf.size()==10 && leaf.substr(0,4)=="RAM-" &&
          leaf.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",4)
          ==std::string::npos,"local output directory name required");
    p.encoded=parseDigest(argv[4]);
    FD dir(open(argv[3],O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    checkLocal(dir.get());
    report(*r,p,readBack(dir.get(),p,false,manifest),argv[3],0);
#endif
    return 0;
} catch(const std::exception &e){fprintf(stderr,"FAIL %s\n",e.what());return 1;}
