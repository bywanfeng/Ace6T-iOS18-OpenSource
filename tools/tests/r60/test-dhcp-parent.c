// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-memory, fail-closed fixture. No host VFS calls. Inputs are synthetic.
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
#include <stdio.h>
#define NODEV ((dev_t)-1)
#define NULLVP NULL
#define VDIR 4
#define VNODE_LOOKUP_NOFOLLOW_ANY 1
#define LOCKPARENT 1
#define WILLBEDIR 2
#define USEDVP 4
#define NOCROSSMOUNT 8
#define NAMEI_NOFOLLOW_ANY 1
#define NAMEI_RESOLVE_BENEATH 2
#define VNODE_UPDATE_NAME 1
#define VNODE_UPDATE_PARENT 2
#define OP_MKDIR 1
#define CREATE 2
#define UIO_SYSSPACE 4
#undef CAST_USER_ADDR_T
#define CAST_USER_ADDR_T(s) (s)
#define EKEEPLOOKING (-7)
typedef int proc_t, vfs_context_t;
typedef struct vnode { int typ,dev,uid,mode,refs,mounted; const char *v_name; void *v_parent; } *vnode_t;
struct componentname {int cn_flags; const char *cn_nameptr; int cn_namelen,cn_hash;};
struct nameidata { struct componentname ni_cnd; int ni_flag; vnode_t ni_dvp,ni_vp; };
struct vnode_attr { int va_uid,va_mode,va_type; };
#define NDINIT(nd,op,what,flags,seg,name,ctx) do {assert((op)==CREATE && (what)==OP_MKDIR && (seg)==UIO_SYSSPACE && (ctx)==1);memset((nd),0,sizeof(*(nd))); (nd)->ni_cnd.cn_nameptr=(name);(nd)->ni_cnd.cn_flags=(flags);}while(0)
#define VATTR_WANTED(v,key) ((void)(v))
#define VATTR_INIT(v) memset((v),0,sizeof(*(v)))
#define VATTR_SET(v,key,value) ((v)->key=(value))
#define VATTR_IS_SUPPORTED(v,key) (fail!=7)
static unsigned fail, creates, auths, updates, starts, finishes;
static struct vnode db, other, child;
static vfs_context_t vfs_context_current(void) { return 1; }
static int vfs_context_ucred(vfs_context_t c) { assert(c==1);return fail==1; }
static int kauth_cred_getuid(int uid) { return uid; }
static int proc_getpid(proc_t p) {return p;}
static int vnode_getattr(vnode_t vp,struct vnode_attr *a,vfs_context_t c){
    assert(c==1 && vp->refs); a->va_mode=vp->mode; a->va_uid=vp->uid; return fail==6?EIO:0;
}
static int vnode_lookup(const char *path, int flags, vnode_t *v,vfs_context_t c){
    assert(c==1);
    if(flags){ assert(flags==VNODE_LOOKUP_NOFOLLOW_ANY && !strcmp(path,"/private/var/db"));
        if(fail==2)return ENOENT;
        *v=&db;
    }else{
        assert(!strcmp(path,"/var/db")); if(fail==8)return ENOENT;
        *v=fail==9?&other:&db;
    }
    ++(*v)->refs;return 0;
}
static int vnode_vtype(vnode_t v) {return v->typ;}
static int vnode_mountedhere(vnode_t v) {return v->mounted;}
static int vnode_mount(vnode_t v) {return v->dev;}
static void vnode_put(vnode_t v) {assert(v && v->refs>0);--v->refs;}
static int plr_check_volume(vnode_t v,int unit,dev_t dev) {
    assert(v==&db && unit==2);return v->dev!=dev || fail==4 ? EXDEV:0;
}
static int namei(struct nameidata *nd) {
    assert(nd->ni_dvp==&db && db.refs==1);
    assert(nd->ni_flag==(NAMEI_NOFOLLOW_ANY | NAMEI_RESOLVE_BENEATH));
    assert(nd->ni_cnd.cn_flags==(LOCKPARENT|WILLBEDIR|USEDVP|NOCROSSMOUNT));
    assert(!strcmp(nd->ni_cnd.cn_nameptr,"dhcpclient"));
    if(fail==10)return ELOOP;
    ++starts;
    nd->ni_dvp=fail==11?&other:&db;
    ++nd->ni_dvp->refs;
    if(fail==13){nd->ni_vp=&child;++child.refs;}
    return 0;
}
static void nameidone(struct nameidata *nd) {assert(nd->ni_dvp->refs>0); ++finishes;}
static int vn_authorize_mkdir(vnode_t v,struct componentname *c,struct vnode_attr *a,vfs_context_t ctx,void *arg) {
    assert(v==&db && (c->cn_flags&USEDVP)==0 && a->va_mode==0700 && a->va_type==VDIR && ctx==1 && !arg);
    ++auths;return fail==14?EACCES:0;
}
static int vn_create(vnode_t v,vnode_t *out,struct nameidata *nd,struct vnode_attr *a,int flags,int mode,void *st,vfs_context_t ctx){
    assert(v==&db && auths==1 && v->refs==2 && nd->ni_dvp==v && a->va_mode==0700);
    assert(!flags && !mode && !st && ctx==1); ++creates;
    if(fail==15)return EROFS;
    if(fail==16)return EKEEPLOOKING;
    if(fail==17)return 0;
    *out=fail==18?&other:&child;
    ++(*out)->refs;
    return 0;
}
static void vnode_update_identity(vnode_t v,vnode_t parent,const char *path,int n,int h,int flags) {
    assert(v==&child && parent==&db && !strcmp(path,"dhcpclient") && !n && !h && flags==3);++updates;
}
#include "parent.inc"
static unsigned option, probes, reports, result;
static bool PE_parse_boot_argn(const char *arg,unsigned *target,size_t bytes){
    assert(!strcmp(arg,"wd") && *target==0 && bytes==sizeof(*target));
    ++probes;
    if (option==3) return false;
    *target=option;
    return true;
}
static int report(const char *fmt,unsigned stage,int rc){
    assert(!strcmp(fmt,"PLR dhcpparent v1 stage=%u rc=%d\n"));
    assert((stage==5 && !rc) || (stage==1 && rc==EXDEV));
    ++reports;
    result=(unsigned)rc;
    return 0;
}
static void run_gate(int seed_rc,dev_t volume) {
    const proc_t p=1;
    dev_t dev[3]={NODEV,NODEV,volume};
#define printf report
#include "gate.inc"
#undef printf
}
static void reset(void){
    creates=auths=updates=starts=finishes=0;
    db=(struct vnode){.uid=fail==5?1:0,.dev=2,.mode=fail==21?0777:0755,.typ=fail==3?0:VDIR,.mounted=fail==12};
    other=(struct vnode){.dev=1,.typ=VDIR};
    child=(struct vnode){.uid=fail==19?1:0,.dev=2,.typ=VDIR,.mode=fail==20?0755:0700};
}
int main(void){
    static const int results[]={0,EACCES,ENOENT,ENOTDIR,EXDEV,EACCES,EIO,EACCES,ENOENT,EXDEV,ELOOP,EXDEV,EXDEV,EEXIST,EACCES,EROFS,EAGAIN,EIO,EXDEV,EACCES,EACCES,EACCES};
    for(fail=0;fail<sizeof(results)/sizeof(results[0]);fail++) {
        reset();
        unsigned stage=0;
        assert(plr_seed_dhcp_parent(1,2,&stage)==results[fail]);
        assert(creates==(!fail || (fail>=15 && fail<=20)));
        assert(updates==(!fail || fail==19 || fail==20));
        assert((stage==5)==(!fail || fail==19 || fail==20));
        assert(starts==finishes && !db.refs && !child.refs && !other.refs);
    }
    fail=0;reset();unsigned stage=0;
    assert(plr_seed_dhcp_parent(0,2,&stage)==EACCES);
    assert(plr_seed_dhcp_parent(2,2,&stage)==EACCES);
    assert(plr_seed_dhcp_parent(1,NODEV,&stage)==EACCES);
    assert(plr_seed_dhcp_parent(1,1,&stage)==EXDEV);
    assert(!auths && !creates && !db.refs);
    // A successful same-build seed and explicit wd=1 are both required.
    for(option=0;option<=3;option++) for(unsigned seeded=0;seeded<=1;seeded++){
        reset();
        probes=reports=result=0;
        run_gate(seeded?0:EIO,2);
        const unsigned enabled=seeded && option==1;
        assert(probes==seeded && reports==enabled && !result);
        assert(auths==enabled && creates==enabled && updates==enabled);
        assert(starts==finishes && !db.refs && !child.refs && !other.refs);
    }
    reset();
    option=1;probes=reports=result=0;
    run_gate(0,1);
    assert(probes==1 && reports==1 && result==EXDEV && !auths && !creates && !db.refs);
    puts("PASS host-only DHCP RAM parent, 26 VFS cases and 9 boot-gate cases, balanced vnode references");
    return 0;
}
