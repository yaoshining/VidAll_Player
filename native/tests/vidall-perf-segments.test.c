/* Actual candidate helper, TLS scope and MPV summary extracted from patched
 * sources. Host verifies isolation, all format arguments and bounded counters;
 * it never claims GPU or physical output execution. */
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "vidall_perf.h"
#include "common/vidall_perf_observation.h"
#include "perf2_scope.inc"
#include "perf2_segments.inc"

struct priv {
    bool perf_observation;
    struct mp_vidall_perf_segments perf_segments;
};
struct vo {struct priv *priv;};
static unsigned log_calls;
#define MP_INFO(vo, ...) do { (void)(vo); log_calls++; printf(__VA_ARGS__); } while (0)
#include "perf2_summary.inc"

static void *other_thread(void *arg)
{
    (void)arg;
    struct pl_vidall_perf_scope local={0};
    assert(!pl_vidall_perf_current());
    assert(!pl_vidall_perf_swap_scope(&local));
    assert(pl_vidall_perf_current()==&local);
    pl_vidall_perf_add(&local.acquire, 9);
    assert(local.acquire.calls==1 && local.acquire.total_ns==9);
    assert(pl_vidall_perf_swap_scope(NULL)==&local);
    return NULL;
}
int main(void)
{
    struct pl_vidall_perf_scope one={0}, two={0};
    assert(!pl_vidall_perf_current());
    assert(!pl_vidall_perf_swap_scope(&one));
    assert(pl_vidall_perf_current()==&one);
    assert(pl_vidall_perf_swap_scope(&two)==&one);
    assert(pl_vidall_perf_swap_scope(&one)==&two);
    pthread_t t;
    assert(!pthread_create(&t,NULL,other_thread,NULL));
    assert(!pthread_join(t,NULL));
    assert(pl_vidall_perf_current()==&one && !one.acquire.calls);
    assert(pl_vidall_perf_swap_scope(NULL)==&one);
    assert(!pl_vidall_perf_current());
    pl_vidall_perf_elapsed(&one.acquire, 100, 140);
    assert(one.acquire.calls==1 && one.acquire.total_ns>=39 && one.acquire.total_ns<=40);
    pl_vidall_perf_elapsed(&one.acquire, 140, 100);
    assert(one.acquire.calls==1);
    pl_vidall_perf_add(&one.acquire, UINT64_MAX);
    assert(one.acquire.calls==2 && one.acquire.total_ns==UINT64_MAX && one.acquire.max_ns==UINT64_MAX);
    struct priv p={0};
    struct vo vo={&p};
    p.perf_segments.swap_start.count=1;
    gpu_perf_segments_summary(&vo,"test");
    assert(log_calls==0); // default off
    p.perf_observation=true;
    p.perf_segments.lp=one;
    gpu_perf_segments_summary(&vo,"test");
    assert(log_calls==4);
    p.perf_segments=(struct mp_vidall_perf_segments){0};
    gpu_perf_segments_summary(&vo,"reset");
    assert(log_calls==4); // no observed swap start
    puts("PASS exact diagnostic TLS scope: default off, nested restore, thread isolation, elapsed/saturation, summary format/reset");
    return 0;
}
