#pragma once
#include <stddef.h>
size_t plr_z_bytes(void);
void *plr_z_init(void *buf,size_t n);
int plr_z_decode(void *dec,void *out,size_t size,const void *src,size_t n);
