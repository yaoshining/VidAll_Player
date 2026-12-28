/* Host proof of upstream-equivalent pair decision and conservative dispatch-submit evidence.
 * No demux, GPU, OHCodec, or device playback is simulated as successful. */
#include <assert.h>
#include <stdio.h>
#include "filters/f_enhancement_pair_state.h"
#include "video/out/dv_draw_observation.h"

static enum mp_dv_pair_action old_decision(bool have_el, int cmp,
                                           bool eof, bool seen, int count)
{
    if (have_el && cmp < 0) return MP_DV_PAIR_STALE;
    if (have_el && cmp == 0) return MP_DV_PAIR_MATCH;
    if (eof) return MP_DV_PAIR_EL_EOF;
    if (have_el && cmp > 0) return MP_DV_PAIR_EL_NEWER;
    if (count >= 8 && seen) return MP_DV_PAIR_QUEUE_FULL;
    return count >= 8 ? MP_DV_PAIR_WAIT_FULL : MP_DV_PAIR_WAIT;
}

int main(void)
{
    unsigned cases = 0;
    for (int have = 0; have < 2; have++)
        for (int cmp = -1; cmp <= 1; cmp++)
            for (int eof = 0; eof < 2; eof++)
                for (int seen = 0; seen < 2; seen++)
                    for (int count = 1; count <= 8; count++) {
                        assert(mp_dv_pair_decide(have, cmp, eof, seen, count, 8) ==
                               old_decision(have, cmp, eof, seen, count));
                        cases++;
                    }

    // Delayed first EL: capacity six (not a claim about device) cannot justify
    // stripping EL. At full eight the original algorithm still waits until
    // real evidence; once observed a full queue may make BL-only fallback.
    assert(mp_dv_pair_decide(false, 0, false, false, 6, 8) == MP_DV_PAIR_WAIT);
    assert(mp_dv_pair_decide(false, 0, false, false, 8, 8) == MP_DV_PAIR_WAIT_FULL);
    assert(mp_dv_pair_decide(true, 0, false, false, 6, 8) == MP_DV_PAIR_MATCH);
    assert(mp_dv_pair_decide(false, 0, false, true, 8, 8) == MP_DV_PAIR_QUEUE_FULL);
    assert(mp_dv_pair_decide(false, 0, true, true, 2, 8) == MP_DV_PAIR_EL_EOF);
    assert(mp_dv_pair_decide(true, 1, false, true, 2, 8) == MP_DV_PAIR_EL_NEWER);
    assert(mp_dv_pair_decide(true, -1, false, true, 2, 8) == MP_DV_PAIR_STALE);
    for (uint64_t n = 0; n < 256; n++)
        assert(mp_dv_observation_checkpoint(n) ==
               (n == 1 || n == 2 || n == 4 || n == 8 || n == 16 ||
                n == 32 || n == 64 || n == 128));

    struct mp_dv_draw_observation o = {0};
    mp_dv_draw_begin(&o);
    mp_dv_dispatch_step(&o, "reshaping"); // ambiguous step is not proof.
    mp_dv_dispatch_step(&o, "vidall-dovi-fel-nlq-extra");
    mp_dv_draw_complete(&o, true);
    assert(mp_dv_draw_submit(&o, true) == 0);
    mp_dv_draw_begin(&o);
    mp_dv_dispatch_step(&o, MP_DV_RESHAPE_STEP);
    mp_dv_draw_complete(&o, false); // unsuccessful whole render
    assert(mp_dv_draw_submit(&o, true) == 0);
    mp_dv_draw_begin(&o);
    mp_dv_dispatch_step(&o, MP_DV_FEL_STEP);
    mp_dv_draw_complete(&o, true);
    assert(mp_dv_draw_submit(&o, false) == 0); // unsuccessful submit
    assert(!o.reshape_submits && !o.fel_submits);

    mp_dv_draw_begin(&o);
    mp_dv_dispatch_step(&o, MP_DV_RESHAPE_STEP);
    mp_dv_dispatch_step(&o, MP_DV_RESHAPE_STEP);
    mp_dv_draw_complete(&o, true);
    assert(mp_dv_draw_submit(&o, true) == MP_DV_RESHAPE);
    assert(o.reshape_submits == 1 && !o.fel_submits);
    mp_dv_draw_begin(&o);
    mp_dv_dispatch_step(&o, MP_DV_RESHAPE_STEP);
    mp_dv_dispatch_step(&o, MP_DV_FEL_STEP);
    mp_dv_draw_complete(&o, true);
    assert(mp_dv_draw_submit(&o, true) == (MP_DV_RESHAPE | MP_DV_FEL));
    assert(o.reshape_submits == 2 && o.fel_submits == 1);
    assert(!mp_dv_draw_submit(&o, true)); // no duplicate/stale attribution
    mp_dv_draw_begin(&o); // cached/no observable dispatch
    mp_dv_draw_complete(&o, true);
    assert(!mp_dv_draw_submit(&o, true));
    assert(o.reshape_submits == 2 && o.fel_submits == 1);
    printf("PASS %u upstream-equivalent pair decisions and conservative DV dispatch-then-submit evidence\n", cases);
}
