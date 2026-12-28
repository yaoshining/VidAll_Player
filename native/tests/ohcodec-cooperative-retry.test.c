/* Compile actual extracted lavc retry implementation with tiny pin/decoder doubles,
 * and actual one-shot worker with pthreads. No GPU or target codec claims. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <errno.h>
#include "filters/ohcodec_lavc_retry_policy.h"
#include "filters/ohcodec_retry_timer.h"

#define AVERROR(n) (-(n))
#define AVERROR_EOF (-1000)
enum { MP_FRAME_NONE, MP_FRAME_PACKET, MP_FRAME_EOF, MP_FRAME_VIDEO };
struct demux_packet { int identity; };
struct mp_frame { int type; void *data; };
#define MP_EOF_FRAME ((struct mp_frame){MP_FRAME_EOF, NULL})
struct mp_pin { struct mp_frame frame; bool need; };
struct lavc_state { bool eof_returned, packets_sent, drain_accepted; unsigned send_retry_count; };
struct mp_filter {
    struct mp_pin *ppins[2];
    void *packet_pool;
    int recv_calls, read_calls, send_calls, null_calls, schedules, wakes,
        pushes, progress, failures, status, send_ret, receive_ret;
    bool schedule_ok;
    struct mp_frame decoded;
};
struct lavc_retry_ops {
    int (*hardware_pending)(struct mp_filter *);
    bool (*schedule)(struct mp_filter *);
    bool eof_only;
};
static struct mp_filter *active;
#define MP_ERR(f, ...) ((void)(f))
#define MP_WARN(f, ...) ((void)(f))
static bool mp_pin_in_needs_data(struct mp_pin *p) {return p->need;}
static struct mp_frame mp_pin_out_read(struct mp_pin *p)
{
    active->read_calls++;
    struct mp_frame out = p->frame;
    p->frame = (struct mp_frame){0};
    return out;
}
static void mp_pin_out_unread(struct mp_pin *p, struct mp_frame fr) {assert(!p->frame.type); p->frame=fr;}
static void mp_pin_in_write(struct mp_pin *p, struct mp_frame fr) {p->frame=fr; p->need=false;}
static void mp_frame_unref(struct mp_frame *f) {*f=(struct mp_frame){0};}
static void mp_filter_wakeup(struct mp_filter *f) {f->wakes++;}
static void mp_filter_internal_mark_failed(struct mp_filter *f) {f->failures++;}
static void mp_filter_internal_mark_progress(struct mp_filter *f) {f->progress++;}
static void demux_packet_pool_push(void *pool, struct demux_packet *p) {(void)pool;(void)p;active->pushes++;}
static int recv_frame(struct mp_filter *f, struct mp_frame *res) {f->recv_calls++;*res=f->decoded;return f->receive_ret;}
static int send_pkt(struct mp_filter *f, struct demux_packet *pkt) {f->send_calls++;f->null_calls += pkt==NULL;return f->send_ret;}
static int pending(struct mp_filter *f) {return f->status;}
static bool schedule(struct mp_filter *f) {f->schedules++;return f->schedule_ok;}
static const struct lavc_retry_ops ops = {pending,schedule,false};
static const struct lavc_retry_ops eof_ops = {pending,schedule,true};

#include "lavc_retry_extract.inc"
static void test_wrapper(void)
{
    struct demux_packet packet={7};
    struct mp_pin input={.frame={MP_FRAME_PACKET,&packet}}, output={.need=true};
    struct mp_filter f={.ppins={&input,&output}, .receive_ret=AVERROR(EAGAIN), .schedule_ok=true, .status=1};
    struct lavc_state state={0};
    active=&f;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.schedules==1 && !f.read_calls && !f.send_calls && input.frame.data==&packet);
    f.status=0; f.send_ret=AVERROR(EAGAIN);
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.schedules==2 && f.read_calls==1 && f.send_calls==1 &&
           input.frame.data==&packet && !state.packets_sent && !f.wakes);
    f.send_ret=0;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.send_calls==2 && f.pushes==1 && state.packets_sent && !input.frame.type);
    input.frame=MP_EOF_FRAME;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.send_calls==3 && f.null_calls==1 && state.drain_accepted);
    int reads=f.read_calls;
    for(int i=0;i<3;i++){
        f.status=i%2;
        lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
        assert(f.read_calls==reads && f.send_calls==3 && f.null_calls==1 && state.drain_accepted);
    }
    f.decoded=(struct mp_frame){MP_FRAME_VIDEO,&packet}; f.receive_ret=0;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(output.frame.type==MP_FRAME_VIDEO && state.drain_accepted && !output.need);
    int recv_calls=f.recv_calls;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.recv_calls==recv_calls); // downstream backpressure: do not decode
    output.need=true; f.decoded=(struct mp_frame){0}; f.receive_ret=AVERROR_EOF;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(output.frame.type==MP_FRAME_EOF && !state.drain_accepted &&
           state.eof_returned && !state.packets_sent && f.null_calls==1);
    // Legacy callers must keep immediate wake and do not depend on pending getter.
    state=(struct lavc_state){0};output.need=true;input.frame=(struct mp_frame){MP_FRAME_PACKET,&packet};
    f.receive_ret=AVERROR(EAGAIN);f.send_ret=AVERROR(EAGAIN);f.status=-1;
    int schedules=f.schedules;
    lavc_process(&f,&state,send_pkt,recv_frame);
    assert(f.wakes==1 && f.schedules==schedules && input.frame.data==&packet);
    reads=f.read_calls;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.failures==1 && f.read_calls==reads);
    f.status=0; f.schedule_ok=true; state.send_retry_count=MP_LAVC_SEND_RETRY_LIMIT-1;
    schedules=f.schedules;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.failures==2 && f.schedules==schedules && input.frame.data==&packet);
    reads=f.read_calls;
    f.status=1;f.schedule_ok=false;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&ops);
    assert(f.failures==3 && f.read_calls==reads);
    puts("PASS actual lavc retry: hardware wait vs packet feed, exact unread, one NULL, downstream demand, real EOF, legacy and failures");
}
static void test_eof_only(void)
{
    struct demux_packet packet={11};
    struct mp_pin input={.frame={MP_FRAME_PACKET,&packet}}, output={.need=true};
    struct mp_filter f={.ppins={&input,&output}, .receive_ret=AVERROR(EAGAIN),
                        .schedule_ok=true, .status=0, .send_ret=AVERROR(EAGAIN)};
    struct lavc_state state={0};
    active=&f;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
    assert(f.wakes==1 && f.schedules==0 && input.frame.data==&packet);
    f.send_ret=0;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
    assert(f.send_calls==2 && f.pushes==1 && !input.frame.type);
    input.frame=MP_EOF_FRAME;
    f.send_ret=AVERROR(EAGAIN);
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
    assert(f.schedules==1 && !state.drain_accepted && input.frame.type==MP_FRAME_EOF);
    f.send_ret=0;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
    assert(state.drain_accepted && f.null_calls==2); // one rejected, one accepted
    int reads=f.read_calls;
    for(int i=0;i<3;i++){
        f.status=1;
        lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
        assert(f.read_calls==reads && f.null_calls==2 && state.drain_accepted);
    }
    f.decoded=(struct mp_frame){MP_FRAME_VIDEO,&packet}; f.receive_ret=0;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
    assert(output.frame.type==MP_FRAME_VIDEO && !output.need && state.drain_accepted);
    output.need=true; f.decoded=(struct mp_frame){0}; f.receive_ret=AVERROR_EOF;
    lavc_process_retry(&f,&state,send_pkt,recv_frame,&eof_ops);
    assert(output.frame.type==MP_FRAME_EOF && !state.drain_accepted && f.null_calls==2);
    puts("PASS exact EOF-only wrapper: ordinary send wake unchanged, rejected NULL retry, accepted NULL not repeated, final frame and real EOF");
}
static atomic_uint callbacks;
static atomic_llong stamp;
static int64_t monotonic_ns(void) {
    struct timespec ts; assert(!clock_gettime(CLOCK_MONOTONIC,&ts));
    return (int64_t)ts.tv_sec*1000000000LL + ts.tv_nsec;
}
static void woke(void *p) {assert(p==&callbacks);atomic_store(&stamp,monotonic_ns());atomic_fetch_add(&callbacks,1);}
static void sleep_ms(unsigned ms) {
    struct timespec t={ms/1000,(long)(ms%1000)*1000000L};
    while(nanosleep(&t,&t)<0) assert(errno==EINTR);
}
static void wait_one(unsigned before) {
    for(unsigned i=0;i<2000 && callbacks==before;i++) sleep_ms(1);
    assert(callbacks==before+1);
}
static void test_timer(void)
{
    struct mp_ohcodec_retry r={0};
    assert(mp_ohcodec_retry_init(&r,woke,&callbacks));
    assert(mp_ohcodec_retry_ready(&r)==1);
    int64_t before=monotonic_ns();
    assert(mp_ohcodec_retry_schedule(&r));
    wait_one(0);
    assert(stamp - before >= MP_OHCODEC_RETRY_NS);
    assert(mp_ohcodec_retry_ready(&r)==1);
    sleep_ms(20); assert(callbacks==1); // one shot, not polling
    // Cancel can race a legitimate prior wake, but none may occur afterward.
    assert(mp_ohcodec_retry_schedule(&r));
    mp_ohcodec_retry_cancel(&r);
    unsigned count=callbacks;
    sleep_ms(25); assert(callbacks==count);
    assert(mp_ohcodec_retry_ready(&r)==1);
    assert(mp_ohcodec_retry_schedule(&r));
    wait_one(count);
    assert(mp_ohcodec_retry_schedule(&r));
    mp_ohcodec_retry_destroy(&r);
    count=callbacks;
    sleep_ms(25); assert(callbacks==count && !r.initialized);
    assert(!mp_ohcodec_retry_schedule(&r));
    puts("PASS actual one-shot retry worker: >=5ms, no recurring spin, cancel/rearm and joined destruction");
}
int main(void) {test_wrapper();test_eof_only();test_timer();return 0;}
