/* Host compiles the actual patched scope helper and option negotiation.
 * These doubles verify policy/binding only, never claim target decoding. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum {STREAM_VIDEO=1, STREAM_AUDIO=2, AV_HWDEVICE_TYPE_OHCODEC=14, AV_OPT_FLAG_READONLY=128};
struct mp_codec_params {bool dovi; unsigned dv_profile;};
struct sh_stream;
struct sh_stream_group {int num_members; struct sh_stream **members; char *lavfi_graph;};
struct sh_stream {int type; bool dependent_track, absent; struct sh_stream_group *group; struct mp_codec_params *codec;};
#include "p7_scope_extract.inc"
typedef struct {unsigned flags;} AVOption;
typedef struct {void *priv_data;} AVCodecContext;
struct mock_codec {bool async_found,eof_found,pending_found,pending_readonly,set_zero_ok,set_one_ok,eof_set_one_ok;
                   int option,eof_option,sets;};
struct mp_ohcodec_retry {bool initialized,init_ok;int ready;};
typedef struct {bool use_hwdec,cooperative_p7_bl,async_ohcodec,async_ohcodec_eof_only;
                struct {int lavc_device;} hwdec; struct mp_ohcodec_retry retry_timer;} vd_ffmpeg_ctx;
struct mp_filter {void *priv;};
#define MP_ERR(f,...) ((void)(f))
#define MP_INFO(f,...) ((void)(f))
static const AVOption async_opt={0}, readonly_opt={AV_OPT_FLAG_READONLY}, writable_opt={0};
static const AVOption *av_opt_find(void *p,const char *name,const char *unit,int flags,int search)
{
    struct mock_codec *c=p;(void)unit;(void)flags;(void)search;
    if (!strcmp(name,"ohcodec_async_receive"))
        return c->async_found?&async_opt:NULL;
    if (!strcmp(name,"ohcodec_async_eof")) return c->eof_found?&async_opt:NULL;
    assert(!strcmp(name,"ohcodec_retry_pending"));
    return c->pending_found?(c->pending_readonly?&readonly_opt:&writable_opt):NULL;
}
static int av_opt_set_int(void *p,const char *name,int64_t value,int flags)
{
    struct mock_codec *c=p;(void)flags;
    assert(value==0||value==1);
    c->sets++;
    if (!strcmp(name,"ohcodec_async_eof")) {
        if (!(value ? c->eof_set_one_ok : c->set_zero_ok)) return -1;
        c->eof_option=value;return 0;
    }
    assert(!strcmp(name,"ohcodec_async_receive"));
    if (!(value ? c->set_one_ok : c->set_zero_ok)) return -1;
    c->option=value;return 0;
}
static void wake_ohcodec_retry(void *p) {(void)p;}
static bool mp_ohcodec_retry_init(struct mp_ohcodec_retry *r,void (*wake)(void*),void *p)
{(void)wake;(void)p;r->initialized=r->init_ok;return r->initialized;}
static int mp_ohcodec_retry_ready(struct mp_ohcodec_retry *r) {return r->ready;}
#include "p7_negotiation_extract.inc"

static struct mock_codec new_codec(void)
{
    return (struct mock_codec){.async_found=true,.eof_found=true,.pending_found=true,.pending_readonly=true,
        .set_zero_ok=true,.set_one_ok=true,.eof_set_one_ok=true,.option=1,.eof_option=1}; // user generic override to test forced0
}
static vd_ffmpeg_ctx new_decoder(bool scope)
{
    return (vd_ffmpeg_ctx){.use_hwdec=true,.cooperative_p7_bl=scope,
        .hwdec={AV_HWDEVICE_TYPE_OHCODEC},.retry_timer={.init_ok=true,.ready=1}};
}
static void legacy(struct sh_stream *s)
{
    assert(!mp_sh_stream_is_dovi_p7_pair_base(s));
    vd_ffmpeg_ctx d=new_decoder(false);struct mp_filter f={&d};
    struct mock_codec c=new_codec();AVCodecContext a={&c};
    assert(configure_ohcodec_retry(&f,&a));
    assert(c.option==0 && c.eof_option==1 && c.sets==3 && d.async_ohcodec && d.async_ohcodec_eof_only && d.retry_timer.initialized);
    c=new_codec(); d=new_decoder(false); c.eof_found=false;
    assert(configure_ohcodec_retry(&f,&a) && c.option==0 && c.sets==1 && !d.async_ohcodec);
}
static void paired(struct sh_stream *s)
{
    assert(mp_sh_stream_is_dovi_p7_pair_base(s));
    vd_ffmpeg_ctx d=new_decoder(true);struct mp_filter f={&d};
    struct mock_codec c=new_codec();AVCodecContext a={&c};
    assert(configure_ohcodec_retry(&f,&a));
    assert(c.option==1 && c.eof_option==1 && c.sets==4 && d.async_ohcodec && !d.async_ohcodec_eof_only && d.retry_timer.initialized);
}
int main(void)
{
    struct mp_codec_params p5={true,5},p8={true,8},p7={true,7},unknown={0},sdr={0};
    struct sh_stream bl={.type=STREAM_VIDEO,.codec=&p5},el={.type=STREAM_VIDEO,.dependent_track=true,.codec=&p7};
    struct sh_stream *members[]={&bl,&el};
    struct sh_stream_group group={2,members,NULL}; bl.group=el.group=&group;
    // ordinary P5/P8 even with false/conflicting sibling, SDR, P7 without live EL
    legacy(&bl);bl.codec=&p8;legacy(&bl);
    bl.group=NULL;bl.codec=&sdr;legacy(&bl);bl.codec=&p7;legacy(&bl);
    bl.group=&group;el.absent=true;legacy(&bl);el.absent=false;
    // P7 interleaved virtual EL and dual-track BL whose config is on EL.
    paired(&bl);bl.codec=&unknown;paired(&bl);
    legacy(&el); // EL itself is never the base scope.
    group.lavfi_graph="other";legacy(&bl);group.lavfi_graph=NULL;
    el.codec=&unknown;legacy(&bl);el.codec=&p7;
    el.type=STREAM_AUDIO;legacy(&bl);el.type=STREAM_VIDEO;
    vd_ffmpeg_ctx d=new_decoder(true);struct mp_filter f={&d};
    struct mock_codec c=new_codec();AVCodecContext a={&c};
    c.async_found=false;c.eof_found=false;assert(configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.sets==0);
    c=new_codec(); d=new_decoder(true); c.async_found=false;
    assert(!configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.eof_option==0);
    c=new_codec(); d=new_decoder(true); c.eof_found=false;
    assert(configure_ohcodec_retry(&f,&a) && d.async_ohcodec && !d.async_ohcodec_eof_only && c.option==1);
    c=new_codec();d=new_decoder(true);c.pending_found=false;
    assert(!configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.option==0);
    c=new_codec();d=new_decoder(true);c.pending_readonly=false;
    assert(!configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.option==0);
    c=new_codec();d=new_decoder(true);d.retry_timer.init_ok=false;
    assert(!configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.option==0);
    c=new_codec();d=new_decoder(true);c.set_one_ok=false;
    assert(!configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.option==0);
    c=new_codec();d=new_decoder(false);c.eof_set_one_ok=false;
    assert(!configure_ohcodec_retry(&f,&a) && !d.async_ohcodec && c.option==0 && c.eof_option==0);
    c=new_codec();d=new_decoder(true);d.use_hwdec=false;
    assert(configure_ohcodec_retry(&f,&a) && c.option==0 && c.eof_option==0 && !d.async_ohcodec);
    puts("PASS exact OHCodec scope and AVOption negotiation: ordinary EOF-only, P7 all-through, old SDK fallback, nonhardware disabled, failures closed");
}
