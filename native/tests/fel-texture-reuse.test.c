/* Exact applied pool helper, with texture handles represented by host doubles.
 * Real Vulkan renderer semantic proof is an independent producer test. */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include "common/vidall_el_texture_pool.h"

static struct pl_fmt_t fmt16 = {.internal_size=2,.caps=PL_FMT_CAP_BLITTABLE};
static struct pl_fmt_t fmt8 = {.internal_size=1,.caps=PL_FMT_CAP_BLITTABLE};
static struct pl_tex_t make_tex(int w,int h,pl_fmt fmt)
{
    return (struct pl_tex_t){.params={.w=w,.h=h,.format=fmt,.sampleable=true,
        .host_writable=true,.blit_src=true},.sampler_type=PL_SAMPLER_NORMAL};
}
static void purge(struct mp_el_texture_pool *p)
{
    unsigned n=0;
    for (unsigned i=0;i<MP_EL_POOL_SLOTS;i++)
        if (mp_el_pool_remove(p,i)) n++;
    assert(n<=MP_EL_POOL_SLOTS && !p->count && !p->bytes);
}
int main(void)
{
    struct mp_el_texture_pool p={.enabled=true,.epoch=1};
    struct pl_tex_t a=make_tex(1920,1080,&fmt16), b=make_tex(960,540,&fmt16);
    uint64_t e=mp_el_pool_bind(&p,7,11);
    assert(e && e==p.epoch && mp_el_pool_current(&p,e));
    pl_tex t=&a, other=&b;
    assert(mp_el_pool_put(&p,e,10,0,&t) && !t && p.count==1 && p.bytes==4147200);
    assert(!mp_el_pool_take(&p,e,10,1,1920,1080,&fmt16));
    assert(!mp_el_pool_take(&p,e,11,0,1920,1080,&fmt16));
    assert(!mp_el_pool_take(&p,e,10,0,960,540,&fmt16));
    assert(!mp_el_pool_take(&p,e,10,0,1920,1080,&fmt8));
    assert(!mp_el_pool_take(&p,e-1,10,0,1920,1080,&fmt16));
    t=mp_el_pool_take(&p,e,10,0,1920,1080,&fmt16);
    assert(t==&a && !p.count && !p.bytes);
    assert(!mp_el_pool_take(&p,e,10,0,1920,1080,&fmt16)); // simultaneous frame cannot alias
    assert(mp_el_pool_put(&p,e,10,1,&other) && !other);
    assert(mp_el_pool_put(&p,e,10,0,&t) && !t);
    assert(p.count==2);
    pl_tex duplicate=&a;
    assert(!mp_el_pool_put(&p,e,10,0,&duplicate) && duplicate==NULL && p.count==2);
    assert(mp_el_pool_bind(&p,7,11)==e);
    assert(!mp_el_pool_bind(&p,7,10) && p.epoch==e);
    uint64_t fresh=mp_el_pool_bind(&p,7,12);
    assert(fresh!=e && !mp_el_pool_current(&p,e));
    struct pl_tex_t stale=make_tex(1920,1080,&fmt16); t=&stale;
    assert(!mp_el_pool_put(&p,e,10,0,&t) && t==&stale); // old final unmap cannot replenish
    purge(&p); // exact caller invalidation path
    t=&a;
    assert(mp_el_pool_put(&p,fresh,10,0,&t));
    uint64_t before=p.epoch;
    assert(!mp_el_pool_bind(&p,0,12) && p.epoch!=before);
    purge(&p);
    fresh=mp_el_pool_bind(&p,7,12);
    t=&a;
    assert(mp_el_pool_put(&p,fresh,10,0,&t));
    mp_el_pool_retire(&p); // seek/reconfig/drain
    assert(!mp_el_pool_current(&p,fresh));
    purge(&p);
    assert(!mp_el_pool_bind(&p,8,1) && !p.enabled); // no cross-session reuse
    purge(&p);
    p=(struct mp_el_texture_pool){.enabled=true,.epoch=1};
    e=mp_el_pool_bind(&p,7,1);
    struct pl_tex_t tiny[MP_EL_POOL_SLOTS+1];
    for(int i=0;i<MP_EL_POOL_SLOTS+1;i++){
        tiny[i]=make_tex(16,16,&fmt16); t=&tiny[i];
        assert(mp_el_pool_put(&p,e,10,0,&t)==(i<MP_EL_POOL_SLOTS));
        assert((t==NULL)==(i<MP_EL_POOL_SLOTS));
    }
    assert(p.count==MP_EL_POOL_SLOTS);
    purge(&p);
    struct pl_tex_t large[5];
    for(int i=0;i<5;i++){
        large[i]=make_tex(1920,1080,&fmt16); t=&large[i];
        assert(mp_el_pool_put(&p,e,10,0,&t)==(i<4));
    }
    assert(p.count==4 && p.bytes<=MP_EL_POOL_BYTES); purge(&p);
    struct pl_tex_t bad=make_tex(INT_MAX,INT_MAX,&fmt16);
    t=&bad; assert(!mp_el_pool_put(&p,e,10,0,&t));
    bad=make_tex(1920,1080,&fmt16); bad.params.export_handle=1;
    t=&bad; assert(!mp_el_pool_put(&p,e,10,0,&t));
    bad=make_tex(1920,1080,&fmt16); bad.params.import_handle=1;
    t=&bad; assert(!mp_el_pool_put(&p,e,10,0,&t));
    bad=make_tex(1920,1080,&fmt16); bad.parent=&a;
    t=&bad; assert(!mp_el_pool_put(&p,e,10,0,&t));
    bad=make_tex(1920,1080,&fmt16); bad.params.host_writable=false;
    t=&bad; assert(!mp_el_pool_put(&p,e,10,0,&t));
    bad=make_tex(1920,1080,&fmt16); bad.sampler_type=PL_SAMPLER_EXTERNAL;
    t=&bad; assert(!mp_el_pool_put(&p,e,10,0,&t));
    p.epoch=UINT64_MAX; mp_el_pool_retire(&p);
    assert(!p.enabled && !mp_el_pool_current(&p,UINT64_MAX));
    puts("PASS exact bounded EL texture pool ownership, mismatches, generations, purge and caps (host doubles)");
}
