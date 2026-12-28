/* Source-extracted branch/metadata contract; no GPU or physical display claim. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef void *pl_gpu;
typedef uint64_t pl_clock_t;
struct pl_peak_detect_params { bool allow_delayed; };
struct sh_color_map_obj { struct { struct pl_peak_detect_params params; void *buf, *readback; } peak; };
struct peak_buf_data { unsigned frame_wg_count[1]; };
struct pl_vidall_perf_scope {
    unsigned peak_delayed_skips, peak_reads_ok, peak_forced_reads, peak_readback;
};
static struct pl_vidall_perf_scope scope;
static unsigned polls, reads, copies, clocks;
static bool busy, read_ok;
static struct pl_vidall_perf_scope *pl_vidall_perf_current(void) { return &scope; }
static pl_clock_t pl_clock_now(void) { return ++clocks; }
static void pl_vidall_perf_elapsed(unsigned *n, pl_clock_t start, pl_clock_t end)
{ assert(end > start); ++*n; }
static bool pl_buf_poll(pl_gpu gpu, void *buf, unsigned timeout)
{ (void)gpu; assert(buf && !timeout); ++polls; return busy; }
static bool pl_buf_read(pl_gpu gpu, void *buf, size_t off, void *data, size_t size)
{ (void)gpu; assert(buf && !off && data && size); ++reads; return read_ok; }
static void pl_buf_copy(pl_gpu gpu, void *dst, size_t d, void *src, size_t s, size_t size)
{ (void)gpu; assert(dst && src && !d && !s && size); ++copies; }
#include "peak_timing.inc"
struct point { float x,y; };
struct pl_raw_primaries { struct point red, green, blue, white; };
struct pl_color_space { int primaries; struct {
    struct pl_raw_primaries prim; float max_luma,min_luma,max_cll,max_fall;
    float max_pq_y,avg_pq_y,scene_max[3],scene_avg;
} hdr; };
enum { PL_COLOR_PRIM_BT_2020 = 1 };
static bool pl_primaries_valid(const struct pl_raw_primaries *p) {return p->red.x != 0;}
static const struct pl_raw_primaries *pl_raw_primaries_get(int p) {
    static const struct pl_raw_primaries valid = {{.7f,.3f},{.17f,.8f},{.13f,.04f},{.31f,.33f}};
    return p == PL_COLOR_PRIM_BT_2020 ? &valid : NULL;
}
typedef struct { struct {
    float displayPrimaryRed[2],displayPrimaryGreen[2],displayPrimaryBlue[2],whitePoint[2];
    float maxLuminance,minLuminance;
} smpte2086; struct {float maxContentLightLevel,maxFrameAverageLightLevel;} cta861; } OH_NativeBuffer_StaticMetadata;
#include "peak_static_metadata.inc"
int main(void)
{
    int src, dst;
    struct sh_color_map_obj obj = {0};
    read_ok=true; busy=true;
    update_peak_buf(NULL,&obj,false);
    assert(!polls&&!reads&&!clocks);
    obj.peak.buf=&src;
    update_peak_buf(NULL,&obj,false); // same-frame: no poll, read despite busy
    assert(!polls&&reads==1&&scope.peak_reads_ok==1);
    obj.peak.params.allow_delayed=true;
    update_peak_buf(NULL,&obj,false); // busy: retain previous measurement
    assert(polls==1&&reads==1&&scope.peak_delayed_skips==1);
    update_peak_buf(NULL,&obj,true); // force read prior before reuse
    assert(polls==1&&reads==2&&scope.peak_forced_reads==1);
    busy=false; obj.peak.readback=&dst;
    update_peak_buf(NULL,&obj,false);
    assert(polls==2&&reads==3&&copies==1&&scope.peak_readback==3&&scope.peak_reads_ok==3);
    read_ok=false; update_peak_buf(NULL,&obj,false);
    assert(polls==3&&reads==4&&copies==2&&scope.peak_reads_ok==3);
    struct pl_color_space c={.primaries=PL_COLOR_PRIM_BT_2020};
    c.hdr.max_luma=1000; c.hdr.min_luma=.005f;c.hdr.max_cll=900;c.hdr.max_fall=400;
    OH_NativeBuffer_StaticMetadata a=get_static_metadata(&c);
    c.hdr.max_pq_y=.9f;c.hdr.avg_pq_y=.2f;c.hdr.scene_max[0]=700;c.hdr.scene_avg=200;
    OH_NativeBuffer_StaticMetadata b=get_static_metadata(&c);
    assert(a.smpte2086.maxLuminance==1000 && a.smpte2086.maxLuminance==b.smpte2086.maxLuminance);
    assert(a.smpte2086.minLuminance==b.smpte2086.minLuminance);
    assert(a.cta861.maxContentLightLevel==b.cta861.maxContentLightLevel&&a.cta861.maxFrameAverageLightLevel==b.cta861.maxFrameAverageLightLevel);
    for(unsigned i=0;i<2;i++){
       assert(a.smpte2086.displayPrimaryRed[i]==b.smpte2086.displayPrimaryRed[i]);
       assert(a.smpte2086.displayPrimaryGreen[i]==b.smpte2086.displayPrimaryGreen[i]);
       assert(a.smpte2086.displayPrimaryBlue[i]==b.smpte2086.displayPrimaryBlue[i]);
       assert(a.smpte2086.whitePoint[i]==b.smpte2086.whitePoint[i]);
    }
    puts("PASS exact V2 peak I/O branches and OHOS static metadata projection; GPU/panel unverified");
    return 0;
}
