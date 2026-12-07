#include "zso_ra_reader.h"
#include <assert.h>
#include <lz4.h>
#include <stdio.h>
#include <string.h>
static void wr32(unsigned char *p,uint32_t n){for(int i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));}
static void wr64(unsigned char *p,uint64_t n){wr32(p,(uint32_t)n);wr32(p+4,(uint32_t)(n>>32));}
struct sparse{uint8_t hdr[24],idx[8],compressed[4096]; uint64_t idx_off,data_off;size_t span;};
static int64_t rd(void *ctx,uint64_t off,void *dst,size_t len){struct sparse *s=ctx; if(off==0&&len==24)memcpy(dst,s->hdr,len);else if(off==s->idx_off&&len==8)memcpy(dst,s->idx,len);else if(off==s->data_off&&len==s->span)memcpy(dst,s->compressed,len);else return -1;return (int64_t)len;}
int main(void){struct sparse s={0};zso_ra_reader_t r;uint8_t plain[2048],out[2048];memset(plain,0x71,sizeof plain);int n=LZ4_compress_default((char*)plain,(char*)s.compressed,sizeof plain,sizeof s.compressed);assert(n>0);s.span=(n+3U)&~3U;uint64_t blk=2200000ULL;s.idx_off=24+4*blk;s.data_off=0x100000100ULL;wr32(s.hdr,ZSO_RA_MAGIC);wr32(s.hdr+4,24);wr64(s.hdr+8,(blk+1)*2048);wr32(s.hdr+16,2048);s.hdr[20]=1;s.hdr[21]=2;wr32(s.idx,(uint32_t)(s.data_off>>2));wr32(s.idx+4,(uint32_t)((s.data_off+s.span)>>2));assert(zso_ra_open(&r,rd,&s,s.data_off+s.span,NULL)==0);assert(zso_ra_read(&r,blk*2048,out,sizeof out,NULL)==0);assert(!memcmp(plain,out,sizeof out));printf("PASS: sparse 64-bit ISO/ZSO offsets, actual LZ4 match compression (physical offset=%llu)\n",(unsigned long long)s.data_off);return 0;}
