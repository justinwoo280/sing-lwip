/* Fragment-timeout replies must use the stack that received the fragment. */
#include "../bridge.c"
#include <lwip/inet_chksum.h>
#include <assert.h>
#include <stdio.h>

static void be16(uint8_t *p, unsigned n) { p[0]=(uint8_t)(n>>8); p[1]=(uint8_t)n; }
static uint64_t create_stack(void) {
    uint8_t cfg[32]={0};
    put32(cfg,1500); cfg[8]=127; cfg[11]=1; cfg[31]=1;
    uint64_t id=sl_create(cfg); assert(id); return id;
}
static void first_fragment(uint64_t id, int v6) {
    uint8_t packet[64]={0};
    unsigned iplen=v6?48:20;
    if (v6) {
        packet[0]=0x60; packet[6]=44; packet[7]=64; be16(packet+4,24);
        packet[8]=0xfd; packet[23]=10; packet[24]=0xfd; packet[39]=20;
        packet[40]=17; be16(packet+42,1); packet[47]=42;
    } else {
        packet[0]=0x45; packet[8]=64; packet[9]=17; be16(packet+2,36);
        be16(packet+4,42); be16(packet+6,0x2000);
        packet[12]=198; packet[13]=18; packet[15]=10;
        packet[16]=198; packet[17]=18; packet[19]=20;
        uint16_t sum=inet_chksum(packet,20); memcpy(packet+10,&sum,2);
    }
    be16(packet+iplen,40000); be16(packet+iplen+2,1234); be16(packet+iplen+4,32);
    assert(sl_input(id,packet,iplen+16)==0);
}
static unsigned replies(sl_context *s, int v6) {
    unsigned count=0;
    for (sl_packet *q=s->out_head;q;q=q->next) {
        if (!v6 && q->len>=28 && q->data[9]==1 && q->data[20]==11) count++;
        if (v6 && q->len>=48 && q->data[6]==58 && q->data[40]==3) count++;
    }
    return count;
}
int main(void) {
    int failed=0;
    for (int v6=0;v6<2;v6++) {
        uint64_t a=create_stack(), b=create_stack();
        first_fragment(a,v6);
        for (unsigned i=0;i<=(v6?IPV6_REASS_MAXAGE:IP_REASS_MAXAGE);i++) {
            if (v6) ip6_reass_tmr(); else ip_reass_tmr();
        }
        unsigned own=replies(context(a),v6),other=replies(context(b),v6);
        printf("IPv%d timeout reply: owner=%u other_stack=%u\n",v6?6:4,own,other);
        failed+=own!=1 || other!=0;
        sl_destroy(a); sl_destroy(b);
    }
    return failed!=0;
}
