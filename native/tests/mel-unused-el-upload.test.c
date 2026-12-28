/* Actual candidate helper source is extracted after all source patches.
 * Only predicate/ownership behavior, not a target renderer performance claim. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
enum { MP_IMGFLAG_HAS_COMPS=1, MP_IMGFLAG_HWACCEL=2 };
enum { FMT_UNKNOWN, FMT_SW, FMT_HW, FMT_NO_COMPS };
enum { PL_COLOR_SYSTEM_UNKNOWN, PL_COLOR_SYSTEM_DOLBYVISION, PL_COLOR_SYSTEM_BT_2020_NC };
struct mp_imgfmt_desc { int num_planes, flags; };
static struct mp_imgfmt_desc mp_imgfmt_get_desc(int fmt)
{
    if (fmt==FMT_SW) return (struct mp_imgfmt_desc){3,MP_IMGFLAG_HAS_COMPS};
    if (fmt==FMT_HW) return (struct mp_imgfmt_desc){1,MP_IMGFLAG_HWACCEL};
    if (fmt==FMT_NO_COMPS) return (struct mp_imgfmt_desc){1,0};
    return (struct mp_imgfmt_desc){0,0};
}
struct mp_image { int imgfmt; struct mp_image *enhancement_layer; };
struct pl_dovi_metadata { bool nlq_active; };
struct pl_color_repr { int sys; const struct pl_dovi_metadata *dovi; };
struct pl_frame { struct pl_color_repr repr; };
#include "mel_upload_guard.inc"
int main(void)
{
    struct mp_image el={.imgfmt=FMT_SW};
    struct mp_image bl={.enhancement_layer=&el};
    struct pl_dovi_metadata mel={false},fel={true};
    struct pl_frame frame={.repr={PL_COLOR_SYSTEM_DOLBYVISION,&mel}};
    assert(!map_enhancement_layer_for_render(&bl,&frame));
    assert(bl.enhancement_layer==&el && frame.repr.dovi==&mel);
    frame.repr.dovi=&fel;
    assert(map_enhancement_layer_for_render(&bl,&frame));
    frame.repr.dovi=&mel;
    assert(!map_enhancement_layer_for_render(&bl,&frame)); // mixed per-frame transition
    frame.repr.dovi=NULL;
    assert(map_enhancement_layer_for_render(&bl,&frame)); // unknown RPU
    frame.repr.dovi=&mel; frame.repr.sys=PL_COLOR_SYSTEM_UNKNOWN;
    assert(map_enhancement_layer_for_render(&bl,&frame)); // do not infer
    frame.repr.sys=PL_COLOR_SYSTEM_BT_2020_NC;
    assert(map_enhancement_layer_for_render(&bl,&frame));
    frame.repr.sys=PL_COLOR_SYSTEM_DOLBYVISION;el.imgfmt=FMT_HW;
    assert(map_enhancement_layer_for_render(&bl,&frame)); // hardware lifecycle unchanged
    el.imgfmt=FMT_UNKNOWN;assert(map_enhancement_layer_for_render(&bl,&frame));
    el.imgfmt=FMT_NO_COMPS;assert(map_enhancement_layer_for_render(&bl,&frame));
    bl.enhancement_layer=NULL;assert(!map_enhancement_layer_for_render(&bl,&frame));
    puts("PASS actual MEL EL guard: known software no-residual only; FEL/unknown/hardware unchanged");
    return 0;
}
