/* Exact extracted B VO helpers and actual scratch/texture pool code;
 * deterministic host doubles, not target GPU execution. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <stddef.h>
#include <stdbool.h>
static bool fail_alloc;
static void *test_realloc(void *p,size_t n){return fail_alloc?NULL:realloc(p,n);}
#define realloc test_realloc
#include "common/vidall_el_chroma_pack.h"
#undef realloc
#include "common/vidall_el_texture_pool.h"
#include "common/vidall_el_upload_observation.h"
#define MP_IMGFLAG_NE 1
#define AV_PIX_FMT_YUV420P10 91
#define PL_CHANNEL_U 1
#define PL_CHANNEL_V 2
#define PL_COLOR_LEVELS_LIMITED 2
enum pl_chroma_location {PL_CHROMA_UNKNOWN, PL_CHROMA_LEFT, PL_CHROMA_CENTER, PL_CHROMA_TOP_LEFT};
struct pl_bit_encoding {int sample_depth,color_depth,bit_shift;};
struct pl_plane {bool flipped; pl_tex texture;};
struct pl_frame {int num_planes; struct pl_plane planes[4]; struct {int levels; struct pl_bit_encoding bits;} repr;};
struct pl_plane_data {enum pl_fmt_type type; int width,height,component_size[4],component_pad[4],component_map[4];
    size_t pixel_stride,row_stride; bool swapped; const void *pixels; pl_buf buf; size_t buf_offset;
    void (*callback)(void *); void *priv;};
struct mp_image {int imgfmt,w,h,stride[4]; uint8_t *planes[4];};
struct frame_priv {uint64_t el_pool_epoch; bool el_pool_recyclable;};
struct pl_filter_config {int tag;};
static const struct pl_filter_config pl_filter_lanczos={1}, other_filter={2}, pl_filter_hermite={3};
struct pl_peak_detect_params {bool allow_delayed;};
struct pl_render_params { const struct pl_filter_config *plane_upscaler,*upscaler,*downscaler,*frame_mixer;
    const struct pl_peak_detect_params *peak_detect_params; int num_hooks; const void *lut;
    bool disable_fbos,force_low_bit_depth_fbos; float antiringing_strength; };
struct pars {struct pl_render_params params;};
static struct pl_peak_detect_params peak;
struct priv {struct mp_el_texture_pool el_pool; struct mp_el_pack_pool el_pack; struct pars *pars;};
struct vo {struct priv *priv;};

struct mp_imgfmt_desc {int flags;};
static bool native_endian=true;
static struct mp_imgfmt_desc mp_imgfmt_get_desc(int f) { (void)f; return (struct mp_imgfmt_desc){native_endian?MP_IMGFLAG_NE:0}; }
static int imgfmt2pixfmt(int f){return f;}
static bool pl_filter_config_eq(const struct pl_filter_config *a,const struct pl_filter_config *b)
{return a && b && a->tag==b->tag;}
static struct pl_fmt_t r16,rg16,f1,f2,f4;
static bool bad_rg, bad_mapping;
static pl_fmt pl_plane_find_fmt(pl_gpu gpu,int map[4],const struct pl_plane_data *d)
{
    (void)gpu;
    if (map) {
        for(int i=0;i<4;i++) map[i]=-1;
        map[0]=d->component_map[0];
        if(d->pixel_stride==4) map[1]=bad_mapping?1:d->component_map[1];
    }
    if(d->pixel_stride==4) return bad_rg?NULL:&rg16;
    return &r16;
}
static pl_fmt pl_find_fmt(pl_gpu gpu,enum pl_fmt_type type,int components,int depth,int host,int caps)
{
    (void)gpu;(void)depth;(void)host;(void)caps;
    if(type!=PL_FMT_FLOAT)return NULL;
    return components==1?&f1:components==2?&f2:components==4?&f4:NULL;
}
static bool format_supported(struct vo *vo, int f,bool u){(void)vo;(void)f;(void)u;return true;}
static bool wrong_bits=false;
static int plane_data_from_imgfmt(struct pl_plane_data d[4],struct pl_bit_encoding *bits,int f,bool u)
{
    (void)f;(void)u;
    *bits=(struct pl_bit_encoding){16,wrong_bits?12:10,0};
    for(int i=0;i<3;i++) d[i]=(struct pl_plane_data){.type=PL_FMT_UNORM,.component_size={16},
        .component_map={i},.pixel_stride=2};
    return 3;
}
static int mp_image_plane_w(struct mp_image *m,int n){return n?m->w/2+m->w%2:m->w;}
static int mp_image_plane_h(struct mp_image *m,int n){return n?m->h/2+m->h%2:m->h;}
static const uint8_t *direct_ptr;
static struct fake_buf direct;
static pl_buf get_dr_buf(struct priv *p,const void *v){(void)p;return v==direct_ptr?&direct:NULL;}
static bool pl_buf_poll(pl_gpu gpu,pl_buf buf,uint64_t t){(void)gpu;(void)buf;(void)t;return false;}
static int source_refs;
static void *mp_image_new_ref(struct mp_image *m){(void)m;++source_refs;return malloc(1);}
static void talloc_free(void *p){if(p){assert(source_refs>0);source_refs--;free(p);}}
static int64_t now;
static int64_t mp_time_ns(void){return ++now;}
static struct pl_tex_t texs[20];
static unsigned tex_next,calls,packed_calls,original_calls,destroy_calls;
static int called_map[20];
static uint8_t expected[2048];
static size_t expected_bytes;
enum mode {SYNC_OK,DELAY_OK,SYNC_FALSE,DELAY_FALSE,NO_CB_FALSE,GPU_FALSE};
static enum mode mode;
static struct {void (*cb)(void *);void *priv;} delayed[16];
static unsigned num_delayed;
static void finish_callbacks(void)
{
    for(unsigned i=0;i<num_delayed;i++)delayed[i].cb(delayed[i].priv);
    num_delayed=0;
}
static bool pl_upload_plane(pl_gpu gpu, struct pl_plane *plane,pl_tex *tex,const struct pl_plane_data *d)
{
    assert(calls<20 && tex_next<20);
    called_map[calls++]=d->component_map[0];
    bool packed=d->pixel_stride==4;
    if(packed) {
        packed_calls++;
        assert(d->component_map[0]==1&&d->component_map[1]==2&&d->callback);
        assert((size_t)d->width*(size_t)d->height*4==expected_bytes);
        assert(memcmp(d->pixels,expected,expected_bytes)==0);
    } else original_calls++;
    if(!*tex){
        struct pl_tex_t *t=&texs[tex_next++];
        *t=(struct pl_tex_t){.params={.w=d->width,.h=d->height,.format=packed?&rg16:&r16,
            .sampleable=true,.host_writable=true,.blit_src=true}};
        *tex=t;
    }
    plane->texture=*tex;
    if(!packed || mode==SYNC_OK || mode==SYNC_FALSE || mode==GPU_FALSE){
        if(d->callback)d->callback(d->priv);
    } else if(mode==DELAY_OK||mode==DELAY_FALSE){
        assert(num_delayed<16);
        delayed[num_delayed].cb=d->callback; delayed[num_delayed++].priv=d->priv;
    }
    if(packed && mode==GPU_FALSE)gpu->failed=true;
    return !packed || mode==SYNC_OK || mode==DELAY_OK;
}
static bool pl_gpu_is_failed(pl_gpu gpu){return gpu->failed;}
static void destroy_el_texture(struct priv *p,pl_tex *tex){(void)p;if(*tex){*tex=NULL;destroy_calls++;}}
#include "el_pack_vo.inc"

static uint8_t ybuf[33*2*29], ubuf[40*15], vbuf[42*15];
static struct mp_image sample;
static struct fake_gpu gpu;
static struct pars pars;
static struct priv p;
static struct vo vo={&p};
static struct frame_priv fp;
static struct mp_vidall_el_upload perf;
static struct pl_frame frame;
static pl_tex tex[4];

static void begin(void)
{
    assert(!num_delayed && !source_refs);
    memset(&p,0,sizeof p); memset(&perf,0,sizeof perf);
    mp_el_pack_pool_init(&p.el_pack);
    p.el_pool.enabled=true; p.el_pool.epoch=1;
    fp=(struct frame_priv){.el_pool_epoch=mp_el_pool_bind(&p.el_pool,7,8),.el_pool_recyclable=true};
    peak=(struct pl_peak_detect_params){0};
    pars.params=(struct pl_render_params){.plane_upscaler=&pl_filter_lanczos,.upscaler=&pl_filter_lanczos,
        .downscaler=&pl_filter_hermite,.peak_detect_params=&peak}; p.pars=&pars;
    gpu=(struct fake_gpu){.limits={true}};
    sample=(struct mp_image){.imgfmt=AV_PIX_FMT_YUV420P10,.w=33,.h=29,
        .stride={66,40,42},.planes={ybuf,ubuf,vbuf}};
    r16=(struct pl_fmt_t){.type=PL_FMT_UNORM,.num_components=1,
        .internal_size=2,.texel_size=2,.texel_align=2,.caps=PL_FMT_CAP_SAMPLEABLE|PL_FMT_CAP_LINEAR|PL_FMT_CAP_BLITTABLE,
        .host_bits={16},.component_depth={16}};
    rg16=(struct pl_fmt_t){.type=PL_FMT_UNORM,.num_components=2,
        .internal_size=4,.texel_size=4,.texel_align=4,.caps=r16.caps,
        .host_bits={16,16},.component_depth={16,16},.sample_order={0,1}};
    f1=(struct pl_fmt_t){.type=PL_FMT_FLOAT,.num_components=1,.component_depth={16},.caps=PL_FMT_CAP_LINEAR|PL_FMT_CAP_RENDERABLE};
    f2=(struct pl_fmt_t){.type=PL_FMT_FLOAT,.num_components=2,.component_depth={16,16},.sample_order={0,1},.caps=f1.caps};
    f4=(struct pl_fmt_t){.type=PL_FMT_FLOAT,.num_components=4,.component_depth={16,16,16,16},.caps=f1.caps};
    for(int row=0;row<15;row++)for(int x=0;x<17;x++){
        uint16_t u=(uint16_t)((row*31+x*7)^0x8020),v=(uint16_t)((row*13+x*19)^0x4010);
        memcpy(ubuf+row*40+x*2,&u,2);memcpy(vbuf+row*42+x*2,&v,2);
        memcpy(expected+(row*17+x)*4,&u,2);memcpy(expected+(row*17+x)*4+2,&v,2);
    }
    expected_bytes=17*15*4;
    native_endian=true;wrong_bits=false;bad_rg=false;bad_mapping=false;direct_ptr=NULL;
}
static bool run(enum mode m, enum pl_chroma_location chroma, bool allow)
{
    frame=(struct pl_frame){.repr.levels=PL_COLOR_LEVELS_LIMITED};memset(tex,0,sizeof tex);
    calls=packed_calls=original_calls=destroy_calls=tex_next=0;
    mode=m; gpu.failed=false;fp.el_pool_recyclable=true;
    return upload_planes_sw(&vo,&gpu,&sample,&frame,tex,&perf,&fp,allow,chroma);
}
static void end(void){finish_callbacks();assert(!source_refs);mp_el_pack_pool_destroy_after_gpu(&p.el_pack);}
static void planar(void){assert(calls==3&&!packed_calls&&original_calls==3&&frame.num_planes==3&&
                      called_map[0]==0&&called_map[1]==1&&called_map[2]==2);}
int main(void)
{
    assert(mp_el_pack_bytes(17,15,40,42)==1020);
    assert(!mp_el_pack_bytes(INT_MAX,15,40,42) && !mp_el_pack_bytes(17,INT_MAX,40,42));
    assert(!mp_el_pack_bytes(17,15,33,42) && !mp_el_pack_bytes(17,15,SIZE_MAX,42));
    uint8_t b[16]={0};assert(!mp_el_pack_uv16(b,sizeof b,ubuf,40,vbuf,42,17,15));
    begin();
    assert(run(SYNC_OK,PL_CHROMA_LEFT,true));
    assert(calls==2&&packed_calls==1&&original_calls==1&&frame.num_planes==2);
    assert(perf.packed_frames==1&&perf.packed_uploads==1&&perf.packed_source_chroma_planes==2&&
           perf.packed_copy_bytes==expected_bytes&&perf.planes_attempted==2&&perf.planes_succeeded==2);
    assert(!atomic_load(&p.el_pack.slots[0].busy)&&p.el_pack.slots[0].capacity==expected_bytes);
    uint8_t *reuse=p.el_pack.slots[0].data;
    assert(run(SYNC_OK,PL_CHROMA_CENTER,true)&&p.el_pack.slots[0].data==reuse); end();
    begin();fail_alloc=true;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();assert(perf.packed_scratch_fallbacks==1);assert(!p.el_pack.slots[0].data&&!p.el_pack.slots[1].data);fail_alloc=false;end();
    begin();bad_rg=true;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();assert(perf.packed_layout_fallbacks==1);end();
    begin();bad_mapping=true;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();rg16.caps &= ~PL_FMT_CAP_LINEAR;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();rg16.component_depth[1]=10;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();wrong_bits=true;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();native_endian=false;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();sample.imgfmt=90;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();f2.component_depth[1]=32;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();assert(perf.packed_filter_precision_fallbacks==1);end();
    begin();f2.caps |= PL_FMT_CAP_STORABLE;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();peak.allow_delayed=true;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();pars.params.frame_mixer=&other_filter;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();pars.params.num_hooks=1;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();pars.params.antiringing_strength=0.5f;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();pars.params.plane_upscaler=&other_filter;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();assert(run(SYNC_OK,PL_CHROMA_TOP_LEFT,true));planar();end();
    begin();assert(run(SYNC_OK,PL_CHROMA_LEFT,false));planar();end();
    begin();gpu.limits.callbacks=false;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();direct_ptr=ubuf;direct.data=ubuf;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();sample.planes[1]=ubuf+14*40;sample.stride[1]=-40;assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();end();
    begin();
    assert(run(SYNC_FALSE,PL_CHROMA_LEFT,true));
    assert(calls==4&&packed_calls==1&&original_calls==3&&destroy_calls==1&&frame.num_planes==3);
    assert(called_map[0]==0&&called_map[1]==1&&called_map[2]==1&&called_map[3]==2);
    assert(p.el_pack.slots[0].quarantined&&!atomic_load(&p.el_pack.slots[0].busy));
    assert(perf.packed_upload_failures==1&&!perf.packed_frames);
    assert(run(DELAY_FALSE,PL_CHROMA_LEFT,true));assert(p.el_pack.slots[1].quarantined&&atomic_load(&p.el_pack.slots[1].busy));
    finish_callbacks();assert(!atomic_load(&p.el_pack.slots[1].busy));
    assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar(); // quarantine never recycled
    end();
    begin();assert(run(NO_CB_FALSE,PL_CHROMA_LEFT,true));assert(p.el_pack.slots[0].quarantined);
    end(); // no outstanding callback; ordinary GPU is gone in actual caller
    begin();assert(!run(GPU_FALSE,PL_CHROMA_LEFT,true));
    assert(calls==2&&packed_calls==1&&original_calls==1&&destroy_calls==1);end();
    begin();assert(run(DELAY_OK,PL_CHROMA_LEFT,true));assert(run(DELAY_OK,PL_CHROMA_LEFT,true));
    assert(atomic_load(&p.el_pack.slots[0].busy)&&atomic_load(&p.el_pack.slots[1].busy));
    assert(p.el_pack.slots[0].data!=p.el_pack.slots[1].data);
    assert(run(SYNC_OK,PL_CHROMA_LEFT,true));planar();
    finish_callbacks();
    assert(run(SYNC_OK,PL_CHROMA_LEFT,true)&&packed_calls==1);end();
    puts("PASS actual FEL packed VO helpers: exact native layout, bytes, leases, fallback and fatal gating (host doubles)");
}
