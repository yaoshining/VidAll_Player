/* Host compile of actual candidate terminal sources + drain-pair routine. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <mpv/ohcodec_terminal.h>
#include "video/out/hwdec/ohcodec_terminal.h"
#include "video/out/hwdec/ohcodec_drain_pair.h"

struct fake_slot { int result, calls, error; };
static int drain(void *ptr, int reason, int *error)
{
    struct fake_slot *slot = ptr;
    assert(reason == 2);
    slot->calls++;
    *error = slot->error;
    return slot->result;
}

static atomic_bool notified;
static void callback(const mpv_ohcodec_terminal_record *rec, void *opaque)
{
    assert(opaque == &notified);
    assert(rec->platform_error == -73);
    assert(rec->stage == MPV_OHCODEC_TERMINAL_DRAIN);
    assert(rec->owner_tag == 123);
    atomic_store(&notified, true);
}

static void *terminal(void *unused)
{
    (void)unused;
    mp_ohcodec_terminal_enter(-73, MP_OHCODEC_TERMINAL_DRAIN, 123);
    assert(!"terminal returned");
    return NULL;
}

int main(void)
{
    for (int bl = 0; bl <= 3; bl++)
        for (int el = 0; el <= 3; el++) {
            struct fake_slot a = {bl, 0, -bl}, b = {el, 0, -el};
            int error = 0;
            int want = bl > el ? bl : el;
            assert(mp_ohcodec_drain_pair(&a, &b, drain, 2, &error) == want);
            assert(a.calls == 1 && b.calls == (bl == 3 ? 0 : 1));
            assert(error == -want);
        }
    struct fake_slot invalid = {8, 0, 0}, untouched = {1, 0, 0};
    int error = 0;
    assert(mp_ohcodec_drain_pair(&invalid, &untouched, drain, 2, &error) == 3);
    assert(error == -1 && untouched.calls == 0);
    assert(mp_ohcodec_drain_pair(NULL, NULL, drain, 2, &error) == 0 && !error);

    assert(mpv_ohcodec_terminal_api_version() == MPV_OHCODEC_TERMINAL_ABI_VERSION);
    assert(mpv_ohcodec_terminal_enable() == MPV_ERROR_UNINITIALIZED);
    mpv_ohcodec_terminal_config cfg = {
        .size = sizeof(cfg), .abi_version = MPV_OHCODEC_TERMINAL_ABI_VERSION,
        .handler = callback, .opaque = &notified,
    };
    assert(!mpv_ohcodec_terminal_register(&cfg));
    assert(mpv_ohcodec_terminal_register(&cfg) == MPV_ERROR_INVALID_PARAMETER);
    assert(!mpv_ohcodec_terminal_enable());
    assert(mp_ohcodec_terminal_begin_creation());
    assert(mp_ohcodec_terminal_end_creation());
    pthread_t worker;
    assert(!pthread_create(&worker, NULL, terminal, NULL));
    struct timespec pause = {0, 1000000};
    for (int i = 0; i < 1000 && !atomic_load(&notified); i++)
        nanosleep(&pause, NULL);
    assert(atomic_load(&notified));
    assert(!mp_ohcodec_terminal_can_start());
    assert(!mp_ohcodec_terminal_begin_creation());
    mpv_ohcodec_terminal_record rec = {
        .size = sizeof(rec), .abi_version = MPV_OHCODEC_TERMINAL_ABI_VERSION,
    };
    assert(mpv_ohcodec_terminal_snapshot(&rec) == 1);
    assert(rec.platform_error == -73 && rec.owner_tag == 123);
    puts("OHCodec candidate host: 16 drain pairs + invalid/empty + real terminal API passed");
    return 0; // process exits; terminal thread never returns.
}
