// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
extern "C" {
#include <GeniSpi.h>
}
namespace plrspi {
inline int select(geni_spi &s,bool active){
    const auto &io=s.se;
    if(io.rd(io.ctx,SE_GENI_STATUS)&GENI_STATUS_M_ACTIVE)return GENI_ERR_IO;
    uint32_t mode=io.rd(io.ctx,SE_GENI_DMA_MODE_EN);
    io.wr(io.ctx,SE_GENI_DMA_MODE_EN,mode&~GENI_DMA_MODE_EN);
    io.wr(io.ctx,SE_GENI_M_IRQ_CLEAR,UINT32_MAX);
    io.wr(io.ctx,SE_GENI_M_CMD0,(active?8u:9u)<<GENI_M_OPCODE_SHIFT);
    int rc=GENI_ERR_TIMEOUT;
    for(unsigned i=0;i<s.poll_limit;i++){
        uint32_t status=io.rd(io.ctx,SE_GENI_M_IRQ_STATUS);
        if(status)io.wr(io.ctx,SE_GENI_M_IRQ_CLEAR,status);
        if(status&GENI_M_ERRORS){rc=GENI_ERR_IO;break;}
        if(status&GENI_M_CMD_DONE){rc=0;break;}
        io.delay_us(io.ctx,1);
    }
    io.wr(io.ctx,SE_GENI_DMA_MODE_EN,mode);
    return rc;
}
inline int transfer(geni_spi *s,const uint8_t *tx,uint8_t *rx,size_t n){
    if(!s || !tx || !n || !s->poll_limit)return GENI_ERR_PARAM;
    int rc=select(*s,true);
    if(rc)return rc;
    rc=geni_spi_transfer(s,tx,rx,n,1);
    int release=select(*s,false);
    return rc?rc:release;
}
}
