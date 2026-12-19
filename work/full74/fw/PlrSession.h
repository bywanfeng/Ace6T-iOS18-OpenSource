/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * BDS opens the only QCOM USB session. The embedded DarwinBoot driver borrows
 * this private protocol and closes it before requesting the final memory map.
 */
#pragma once
#include <Uefi.h>
#define PLR_SESSION_GUID {0x5979aa8f,0x3249,0x4626,{0x93,0x40,0x20,0x63,0x74,0x74,0x01,0x01}}
typedef struct {
  UINT64 nonce, rx, tx;
  VOID *owner;
  int (*send)(VOID *,const VOID *,UINTN);
  int (*receive)(VOID *,VOID *,UINTN);
  int (*close)(VOID *);
  unsigned closed,failed;
} PlrSession;
static inline int PlrLog(PlrSession *s,UINT64 stage,UINT64 status,UINT64 a,UINT64 b,UINT64 c,UINT64 d){
  if(!s || !s->owner || s->closed || s->failed)return 0;
  UINT64 words[8]={0x474f4c3831524c50ULL,s->nonce,stage,status,a,b,c,d};
  if(!s->send(s->owner,words,sizeof(words))){s->failed=1;return 0;}
  return 1;
}
static inline int PlrStopSession(PlrSession *s) {
  if(!s || !s->owner || s->closed)return 0;
  int ok=s->close(s->owner);
  s->closed=ok;
  s->owner=NULL;
  return ok && !s->failed;
}
