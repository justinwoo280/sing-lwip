/* Real handshake, partial ACK and output pressure during GSO retransmission. */
#define main existing_gso_regressions
#include "gso.c"
#undef main

static int run(int v6) {
    uint32_t server;
    sl_connection *c=connect_peer(v6,1,&server);
    sl_context *s=c->owner;
    unsigned hlen=(v6?40:20)+20;
    uint8_t data[4800]; memset(data,0x7b,sizeof(data));
    /* Model an established transfer whose congestion window has grown. */
    c->tcp->cwnd=12000;
    assert(sl_write(c->id,data,sizeof(data),NULL)==sizeof(data));
    assert(s->out_head && s->out_head->len==hlen+sizeof(data));
    drain(s);
    input_tcp(s->id,v6,server+3600,65535,0);
    assert(c->tcp->lastack==server+3600 && c->tcp->unacked->len==4800);
    s->out_bytes=(4u<<20)-1600;
    c->tcp->rtime=c->tcp->rto-1;
    tcp_slowtmr();
    assert(c->tcp->cwnd==1200 && c->tcp->gso_off_timer);
    /* The queue can drain between retries. Timer polling must resume the tail. */
    s->out_bytes=0;
    for (sl_packet *p=s->out_head;p;p=p->next) s->out_bytes+=p->len;
    drain(s);
    for (unsigned i=0;i<4;i++) sl_tick();
    unsigned tail=0;
    for (sl_packet *p=s->out_head;p;p=p->next) {
        /* sl_tick also emits IPv6 neighbor/router discovery traffic. */
        if (v6 ? (p->data[0]>>4)!=6 || p->data[6]!=6 : (p->data[0]>>4)!=4 || p->data[9]!=6) continue;
        unsigned len=p->len-hlen;
        uint32_t seq=read_be32(p->data+hlen-16);
        assert(seq+len<=server+sizeof(data));
        if (seq==server+3600 && len==1200) {
            assert(!memcmp(p->data+hlen,data+3600,len)); tail++;
        }
    }
    printf("IPv%d bridge partial-ACK fallback: tail_packets=%u\n",v6?6:4,tail);
    int failed=tail!=1;
    if (!failed) {
        input_tcp(s->id,v6,server+sizeof(data),65535,0);
        assert(!c->tcp->unsent && !c->tcp->unacked && c->tcp->snd_buf==TCP_SND_BUF);
    }
    sl_destroy(s->id);
    return failed;
}
int main(void) {
    int failed=run(0); failed+=run(1);
    assert(!contexts && !rx_free && !rx_retained && !alloc_retained);
    return failed!=0;
}
