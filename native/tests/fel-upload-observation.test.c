/* Actual patched helper and log formatting, host-only (no GPU timing claim). */
#include <assert.h>
#include <stdio.h>
#include "common/vidall_el_upload_observation.h"
struct priv { bool perf_observation; struct mp_vidall_el_upload el_upload_perf; struct {unsigned count; uint64_t bytes;} el_pool; };
struct vo { struct priv *priv; };
static unsigned log_calls;
#define MP_INFO(vo, ...) do { (void)(vo); log_calls++; printf(__VA_ARGS__); } while (0)
#include "fel_summary.inc"
int main(void)
{
    struct priv p={0}; struct vo vo={&p};
    gpu_el_upload_summary(&vo,"off"); assert(log_calls==0);
    struct mp_vidall_el_upload *s=&p.el_upload_perf;
    mp_el_plane_begin(NULL,true,true,1920,1080,2,3840,0);
    mp_el_plane_begin(s,true,true,1920,1080,2,3840,0);
    mp_el_plane_end(s,true,0,1,100,300);
    mp_el_plane_begin(s,false,false,960,540,2,2048,1);
    mp_el_plane_end(s,true,1,1,500,700);
    mp_el_plane_begin(s,false,true,960,540,2,2048,1);
    mp_el_plane_end(s,true,1,2,700,710);
    mp_el_plane_begin(s,false,false,960,540,2,2048,2);
    mp_el_plane_end(s,false,2,0,800,830);
    mp_el_frame_end(s,true,100,900);mp_el_frame_end(s,false,1000,1100);
    mp_el_destroy(s,1200,1210);
    assert(s->planes_attempted==4&&s->planes_succeeded==3&&s->direct_buf==1&&s->host_pointer==3&&s->callback_requested==2);
    assert(s->logical_bytes==7257600&&s->stride_bytes==7464960);
    assert(s->new_handle_after==1&&s->same_handle_after==1&&s->changed_handle_after==1&&s->no_handle_after==1);
    assert(s->no_handle_before==1&&s->existing_handle_before==3&&s->destroy_calls==1);
    assert(s->frame_upload.count==2&&s->frames_succeeded==1&&s->frames_failed==1&&s->frame_upload.total_ns==900);
    assert(s->plane_upload.count==4&&s->plane_upload.total_ns==440&&s->destroy_call.total_ns==10);
    assert(!s->existing_direct_wait.count);
    uint64_t n=UINT64_MAX-1;mp_el_add(&n,2);assert(n==UINT64_MAX);
    assert(mp_el_mul(UINT64_MAX,2)==UINT64_MAX);
    p.perf_observation=true;gpu_el_upload_summary(&vo,"checkpoint");assert(log_calls==1);
    gpu_el_upload_summary(&vo,"destroy-final");assert(log_calls==2);
    puts("PASS actual EL upload counter semantics and summary; no GPU completion claim");
    return 0;
}
