/* Compiled against the actual patched header; no device/performance claim. */
#include "common/vidall_perf_observation.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct mp_vidall_perf_frames f={0};
    assert(!mp_vidall_perf_checkpoint(0));
    for (int i=0;i<240;i++)
        mp_vidall_perf_frame(&f, i/60.0, true, 10000000 + (int64_t)i*16666667);
    assert(f.count==240 && f.valid_pts==240 && f.adjacent_distinct==240 && !f.nonmonotonic);
    assert(f.last_ns-f.first_ns==239*16666667LL);
    assert(mp_vidall_perf_checkpoint(128) && !mp_vidall_perf_checkpoint(240));
    mp_vidall_perf_frame(&f,239/60.0,true,f.last_ns+1);
    mp_vidall_perf_frame(&f,NAN,true,f.last_ns+1);
    mp_vidall_perf_frame(&f,0,false,f.last_ns+1);
    mp_vidall_perf_frame(&f,0,true,f.last_ns+1);
    assert(f.count==244 && f.valid_pts==242 && f.adjacent_distinct==241 && f.nonmonotonic==1);
    f=(struct mp_vidall_perf_frames){0};
    mp_vidall_perf_frame(&f,0,true,77);
    assert(f.count==1 && f.adjacent_distinct==1 && f.first_ns==77);
    struct mp_vidall_perf_time t={0};
    mp_vidall_perf_duration(&t,10,30);
    mp_vidall_perf_duration(&t,30,30);
    mp_vidall_perf_duration(&t,30,29);
    mp_vidall_perf_duration(&t,-1,100);
    assert(t.count==2 && t.total_ns==20 && t.max_ns==20);
    mp_vidall_perf_time_add(&t,UINT64_MAX);
    assert(t.count==3 && t.total_ns==UINT64_MAX && t.max_ns==UINT64_MAX);
    printf(MP_VIDALL_PERF_FRAMES_FMT "\n",MP_VIDALL_PERF_FRAMES_ARGS(f));
    puts("PASS stage aggregate: 240 distinct PTS, repeat/unknown/nonmonotonic, reset, checkpoint, monotonic durations and saturation");
    return 0;
}
