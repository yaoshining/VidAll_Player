/* Test-only: actual software Vulkan render/download at float16-or-better precision.
 * No OHCodec, swapchain, RPU/FEL or physical display performance claim. */
#include <libplacebo/vulkan.h>
#include <libplacebo/renderer.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

enum { W=64, H=64, N=12, LEN=W*H*4 };
static float pixels[LEN], reference[N][LEN], observed[LEN];
static float prior_peak[N], prior_avg[N], prior_scene[N];

static void fill(unsigned frame)
{
    // St2084-encoded signal values, synthetic dark/bright/flash/fade/saturated bars.
    static const float base[N]={.15f,.15f,.75f,.75f,.15f,.85f,.15f,.30f,.45f,.60f,.75f,.15f};
    for (unsigned y=0;y<H;y++) for(unsigned x=0;x<W;x++){
        unsigned i=(y*W+x)*4;
        float c=base[frame]*(.65f + .35f*x/(W-1));
        pixels[i]=c;pixels[i+1]=y<H/2?c:c*.45f;pixels[i+2]=y<H/2?c:c*.7f;pixels[i+3]=1;
    }
}

static void run(pl_gpu gpu, pl_fmt fmt, bool compare)
{
    pl_renderer rr=pl_renderer_create(gpu->log,gpu);assert(rr);
    pl_tex input=pl_tex_create(gpu,pl_tex_params(.w=W,.h=H,.format=fmt,.host_writable=true,.sampleable=true));
    pl_tex output=pl_tex_create(gpu,pl_tex_params(.w=W,.h=H,.format=fmt,.host_readable=true,.renderable=true,.storable=!!(fmt->caps & PL_FMT_CAP_STORABLE)));
    assert(input && output);
    struct pl_color_space src=pl_color_space_hdr10,dst=pl_color_space_hdr10;
    src.hdr.max_luma=1000;src.hdr.min_luma=.005f;
    dst.hdr.max_luma=400;dst.hdr.min_luma=.005f;
    struct pl_frame image={
        .num_planes=1,.planes={{.texture=input,.components=4,.component_mapping={0,1,2,3}}},
        .repr={.sys=PL_COLOR_SYSTEM_RGB,.levels=PL_COLOR_LEVELS_FULL,.alpha=PL_ALPHA_INDEPENDENT},.color=src
    };
    struct pl_frame target={
        .num_planes=1,.planes={{.texture=output,.components=4,.component_mapping={0,1,2,3}}},
        .repr={.sys=PL_COLOR_SYSTEM_RGB,.levels=PL_COLOR_LEVELS_FULL,.alpha=PL_ALPHA_INDEPENDENT},.color=dst
    };
    struct pl_render_params params=pl_render_default_params;
    struct pl_peak_detect_params peak=pl_peak_detect_default_params;
    struct pl_color_map_params map=pl_color_map_default_params;
    peak.allow_delayed=false;
    map.tone_mapping_function=&pl_tone_map_bt2390;
    params.peak_detect_params=&peak;params.color_map_params=&map;
    params.dither_params=NULL; // deterministic floating-point reference, not device dither claim
    struct pl_vidall_perf_scope perf={0};
    assert(!pl_vidall_perf_swap_scope(&perf));
    for(unsigned frame=0;frame<N;frame++){
        fill(frame);
        assert(pl_tex_upload(gpu,pl_tex_transfer_params(.tex=input,.ptr=pixels)));
        unsigned long long old_reads=perf.peak_reads_ok;
        assert(pl_render_image(rr,&image,&target,&params));
        struct pl_hdr_metadata m={0};
        assert(pl_renderer_get_hdr_metadata(rr,&m));
        assert(perf.peak_reads_ok>old_reads && !perf.peak_delayed_skips);
        assert(pl_renderer_get_errors(rr).errors==PL_RENDER_ERR_NONE);
        assert(pl_tex_download(gpu,pl_tex_transfer_params(.tex=output,.ptr=observed)));
        pl_gpu_finish(gpu);
        for(unsigned i=0;i<LEN;i++)assert(isfinite(observed[i]));
        assert(m.max_pq_y>0 && m.avg_pq_y>0 && m.scene_avg>0);
        if(compare){
            assert(!memcmp(reference[frame],observed,sizeof(observed)));
            assert(m.max_pq_y==prior_peak[frame] && m.avg_pq_y==prior_avg[frame] && m.scene_avg==prior_scene[frame]);
        }else{
            memcpy(reference[frame],observed,sizeof(observed));
            prior_peak[frame]=m.max_pq_y;prior_avg[frame]=m.avg_pq_y;prior_scene[frame]=m.scene_avg;
        }
        printf("frame=%u peak=%f avg=%f scene_avg=%f sample=%f same_frame=%d\n",frame,m.max_pq_y,m.avg_pq_y,m.scene_avg,observed[0],compare);
    }
    assert(pl_vidall_perf_swap_scope(NULL)==&perf);
    assert(perf.peak_reads_ok>=N);
    pl_tex_destroy(gpu,&input);pl_tex_destroy(gpu,&output);pl_renderer_destroy(&rr);
}

int main(void)
{
    pl_vulkan vk=pl_vulkan_create(NULL,pl_vulkan_params(.allow_software=true));
    assert(vk);
    pl_gpu gpu=vk->gpu;
    VkPhysicalDeviceProperties props={0};
    vkGetPhysicalDeviceProperties(vk->phys_device,&props);
    assert(props.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU);
    pl_fmt fmt=pl_find_fmt(gpu,PL_FMT_FLOAT,4,16,32,PL_FMT_CAP_SAMPLEABLE|PL_FMT_CAP_RENDERABLE);
    assert(fmt && fmt->component_depth[0]>=16 && fmt->texel_size==4*sizeof(float));
    printf("software Vulkan device=%s format=%s depth=%d host_bytes=%zu\n",props.deviceName,fmt->name,fmt->component_depth[0],(size_t)fmt->texel_size);
    run(gpu,fmt,false);
    run(gpu,fmt,true);
    assert(memcmp(reference[0],reference[2],sizeof(observed))!=0);
    assert(prior_peak[0]!=prior_peak[2]);
    pl_vulkan_destroy(&vk);
    puts("PASS exact V2 same-frame HDR renderer repeated baseline: 12/12 per-frame bit-exact texture downloads and metadata");
}
