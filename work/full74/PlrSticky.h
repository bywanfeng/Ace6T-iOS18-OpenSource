// SPDX-License-Identifier: BSD-2-Clause-Patent
// Keep a bounded set of distinct warnings under the live six-line tail.
// One SEC serial shim serves all vendor images. Never touch USB in this hook.
STATIC BOOLEAN PlrContains(CONST CHAR8 *line,UINTN len,CONST CHAR8 *key) {
  for(UINTN i=0;i<len;i++){
    UINTN j=0;
    while(key[j] && i+j<len){
      CHAR8 ch=line[i+j];
      if(ch>='A' && ch<='Z')ch+='a'-'A';
      if(ch!=key[j])break;
      j++;
    }
    if(!key[j])return TRUE;
  }
  return FALSE;
}
STATIC VOID PlrSticky(VOID) {
  STATIC UINT64 cursor,driver[10],hits[10],sequence;
  STATIC UINTN len;
  STATIC CHAR8 line[256];
  volatile PLR_TRACE_DATA *q=PLR_TRACE;
  UINT64 last=q->serial;
  if(last<cursor || last-cursor>PLR_SERIAL_SIZE) {
    cursor=last>PLR_SERIAL_SIZE ? last-PLR_SERIAL_SIZE : 0;
    len=0;
  }
  while(cursor<last){
    UINT8 c=q->text[(cursor++)&(PLR_SERIAL_SIZE-1)];
    if(c!='\r' && c!='\n') {
      if(len<sizeof(line))line[len++]=(c>=32 && c<127)?c:' ';
      continue;
    }
    UINTN n=len;
    len=0;
    if(!n || !(PlrContains(line,n,"fail") || PlrContains(line,n,"assert") ||
      PlrContains(line,n,"not found") || PlrContains(line,n,"not ready") ||
      PlrContains(line,n,"timeout") || PlrContains(line,n,"timed out") ||
      PlrContains(line,n,"unable") || PlrContains(line,n,"error") ||
      PlrContains(line,n,"unsupported") || PlrContains(line,n,"invalid")))continue;
    // Keep one latest warning per dispatch context. Repeats update the
    // count in place. The unabridged bytes remain in the RAM serial ring.
    UINTN row=0;
    UINT64 group=q->usbPhase?0x555342:q->driver;
    while(row<10 && (!hits[row] || driver[row]!=group))row++;
    if(row==10){row=sequence++%10;driver[row]=group;hits[row]=0;}
    UINTN hit=++hits[row];
    CHAR8 out[60];
    for(UINTN i=0;i<60;i++)out[i]=' ';
    out[0]=hit>99?'+':'0'+(hit/10)%10;out[1]=hit>99?'+':'0'+hit%10;
    for(UINTN i=0;i<4;i++)out[3+i]=q->usbPhase?"USB "[i]:"0123456789ABCDEF"[(group>>(12-i*4))&15];
    for(UINTN i=0;i<n && i<52;i++)out[i+8]=(n>52 && i>=36)?(i==36?'~':line[n-52+i]):line[i];
    PlrRender(1520+row*51,60,out,3,q->usbPhase?0xffffa371:0xffb7cadb);
  }
}
