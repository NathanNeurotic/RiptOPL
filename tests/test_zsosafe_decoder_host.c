/* Exercise the exact production decoder, with blocks encoded by real liblz4. */
#include <assert.h>
#include <lz4.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "../src/sources/zso_ra_reader.c"
static uint32_t state=0x20261207U;
static uint32_t rng(void){state^=state<<13;state^=state>>17;state^=state<<5;return state;}
int main(void){
    unsigned char plain[2048], packed[4096], out[2050];
    unsigned count=0;
    for(unsigned trial=0;trial<100;trial++){
        unsigned period=1+(rng()%512);
        for(unsigned j=0;j<period;j++)plain[j]=(unsigned char)rng();
        for(unsigned j=period;j<sizeof plain;j++)plain[j]=plain[j%period];
        int n=LZ4_compress_default((const char*)plain,(char*)packed,2048,sizeof packed);
        assert(n>0 && n<=2048);
        for(unsigned align=0;align<=11;align++){
            size_t padding=(1U<<align)-1U;
            size_t span=((size_t)n+padding)&~padding;
            memset(packed+n,0xa5,span-(size_t)n);
            memset(out,0xcc,sizeof out);
            assert(decode_block(packed,span,out+1,2048,padding)==2048);
            assert(!memcmp(plain,out+1,2048)&&out[0]==0xcc&&out[2049]==0xcc);
            count++;
        }
        assert(decode_block(packed,(size_t)n-1,out+1,2048,0)<0);
    }
    const uint8_t zero_offset[]={0x10,0x42,0,0};
    const uint8_t overrun[]={0xF0,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    assert(decode_block(zero_offset,sizeof zero_offset,out+1,2048,0)<0);
    assert(decode_block(overrun,sizeof overrun,out+1,2048,0)<0);
    printf("PASS: %u production decoder cases, nonzero alignment padding, truncated literals and invalid match offsets\n",count);
    return 0;
}
