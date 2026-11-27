/* UDP writes are one transaction in the serialized, in-memory output queue. */
#include "../bridge.c"
#include <lwip/inet_chksum.h>
#include <assert.h>
#include <stdio.h>

static void be16(uint8_t *p, unsigned n) { p[0]=(uint8_t)(n>>8); p[1]=(uint8_t)n; }
static unsigned read16(const uint8_t *p) { return ((unsigned)p[0]<<8)|p[1]; }

static sl_connection *peer(int v6) {
    uint8_t cfg[32]={0}, packet[49]={0};
    put32(cfg,1500); cfg[8]=127; cfg[11]=1; cfg[31]=1;
    uint64_t id=sl_create(cfg); assert(id);
    unsigned iplen=v6?40:20;
    if (v6) {
        packet[0]=0x60; packet[6]=17; packet[7]=64; be16(packet+4,9);
        packet[8]=0xfd; packet[23]=10; packet[24]=0xfd; packet[39]=20;
    } else {
        packet[0]=0x45; packet[8]=64; packet[9]=17; be16(packet+2,29);
        packet[12]=198; packet[13]=18; packet[15]=10;
        packet[16]=198; packet[17]=18; packet[19]=20;
        uint16_t sum=inet_chksum(packet,20); memcpy(packet+10,&sum,2);
    }
    uint8_t *u=packet+iplen;
    be16(u,40000); be16(u+2,1234); be16(u+4,9); u[8]=0xa7;
    struct pbuf *p=pbuf_alloc(PBUF_RAW,9,PBUF_RAM); assert(p);
    assert(pbuf_take(p,u,9)==ERR_OK);
    uint16_t sum;
    if (v6) {
        ip6_addr_t src={0},dst={0}; memcpy(src.addr,packet+8,16); memcpy(dst.addr,packet+24,16);
        sum=ip6_chksum_pseudo(p,17,9,&src,&dst);
    } else {
        ip4_addr_t src,dst; memcpy(&src.addr,packet+12,4); memcpy(&dst.addr,packet+16,4);
        sum=inet_chksum_pseudo(p,17,9,&src,&dst);
    }
    if (!sum) sum=0xffff;
    memcpy(u+6,&sum,2); pbuf_free(p);
    assert(sl_input(id,packet,iplen+9)==0);
    sl_connection *c=context(id)->dirty_head;
    assert(c && c->udp && context(id)->count==1);
    uint8_t data;
    assert(sl_read(c->id,&data,1,NULL)==1 && data==0xa7);
    return c;
}

static void drain(sl_context *s) {
    uint8_t buffer[65543];
    while (s->out_head) assert(sl_output(s->id,buffer,sizeof(buffer))>0);
    assert(!s->out_bytes);
}

static int run(int v6) {
    sl_connection *c=peer(v6);
    sl_context *s=c->owner;
    uint8_t data[4000], reassembled[4008];
    for (unsigned i=0;i<sizeof(data);i++) data[i]=(uint8_t)(i*31+7);
    assert(sl_write(c->id,data,10,c->address)==10);
    sl_packet *saved=s->out_tail;
    /* Inject pressure: one fragment fits, but the complete datagram does not.
     * Existing output must survive while the partial new datagram is removed. */
    uint32_t before=(4u<<20)-1600;
    s->out_bytes=before;
    int32_t result=sl_write(c->id,data,sizeof(data),c->address);
    int unchanged=s->out_tail==saved && !saved->next && s->out_bytes==before;
    printf("IPv%d UDP pressure: result=%d queue_unchanged=%d\n",v6?6:4,(int)result,unchanged);
    int failed=result!=-5 || !unchanged;
    s->out_bytes=0;
    for (sl_packet *q=s->out_head;q;q=q->next) s->out_bytes+=q->len;
    drain(s);

    assert(sl_write(c->id,data,sizeof(data),c->address)==sizeof(data));
    unsigned seen=0;
    for (sl_packet *q=s->out_head;q;q=q->next) {
        unsigned hlen=v6?48:20;
        unsigned flags=read16(q->data+(v6?42:6));
        unsigned offset=v6?(flags&0xfff8):(flags&0x1fff)*8;
        unsigned n=q->len-hlen;
        assert(q->len<=1500 && offset==seen && seen+n<=sizeof(reassembled));
        memcpy(reassembled+offset,q->data+hlen,n); seen+=n;
        assert(!!(flags&(v6?1:0x2000))==(seen<sizeof(reassembled)));
    }
    assert(seen==sizeof(reassembled) && !memcmp(reassembled+8,data,sizeof(data)));
    drain(s); sl_destroy(s->id);
    return failed;
}

int main(void) {
    int failed=run(0); failed+=run(1);
    assert(!contexts && !rx_free && !rx_retained && !alloc_retained);
    return failed?1:0;
}
