#!/usr/bin/env python3
"""执行派生 mpv 的真实 reset/set_pause/start；SDK 替身只允许 RUNNING 进入 Pause。"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
src = (Path(sys.argv[1])/'audio/out/ao_ohaudio.c').read_text()


def function(name):
    match = re.search(r'^static [\w *]+\b'+name+r'\([^;]*?\)\s*\n\{.*?^\}', src, re.M | re.S)
    return match[0] if match else ''


code = r'''
#include "host_recovery.h"
#include <assert.h>
#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>
#define mp_mutex_lock pthread_mutex_lock
#define mp_mutex_unlock pthread_mutex_unlock
#define mp_cond_signal pthread_cond_signal
typedef enum { AUDIOSTREAM_STATE_NEW, AUDIOSTREAM_STATE_PREPARED, AUDIOSTREAM_STATE_RUNNING,
    AUDIOSTREAM_STATE_STOPPED, AUDIOSTREAM_STATE_RELEASED, AUDIOSTREAM_STATE_PAUSED } OH_AudioStream_State;
typedef enum { AUDIOSTREAM_SUCCESS, AUDIOSTREAM_ERROR_INVALID_PARAM, AUDIOSTREAM_ERROR_ILLEGAL_STATE } OH_AudioStream_Result;
typedef struct { OH_AudioStream_State state; int queries, pauses, invalid, flushes, starts; bool fail_query, fail_pause; } OH_AudioRenderer;
struct priv {OH_AudioRenderer *renderer; unsigned long long recovery_token; bool timestamp_valid;
             pthread_mutex_t timing_lock; pthread_cond_t timing_wakeup; int timing_resets;};
struct ao {struct priv *priv;};
OH_AudioStream_Result OH_AudioRenderer_GetCurrentState(OH_AudioRenderer *r, OH_AudioStream_State *state) {
    ++r->queries;
    if (r->fail_query) return AUDIOSTREAM_ERROR_INVALID_PARAM;
    *state = r->state; return AUDIOSTREAM_SUCCESS;
}
OH_AudioStream_Result OH_AudioRenderer_Pause(OH_AudioRenderer *r) {
    ++r->pauses;
    if (r->state != AUDIOSTREAM_STATE_RUNNING) { ++r->invalid; return AUDIOSTREAM_ERROR_ILLEGAL_STATE; }
    if (r->fail_pause) return AUDIOSTREAM_ERROR_ILLEGAL_STATE;
    r->state = AUDIOSTREAM_STATE_PAUSED; return AUDIOSTREAM_SUCCESS;
}
OH_AudioStream_Result OH_AudioRenderer_Start(OH_AudioRenderer *r) {
    ++r->starts; r->state = AUDIOSTREAM_STATE_RUNNING; return AUDIOSTREAM_SUCCESS;
}
OH_AudioStream_Result OH_AudioRenderer_Flush(OH_AudioRenderer *r) { ++r->flushes; return AUDIOSTREAM_SUCCESS; }
static void reset_timing(struct priv *p) { ++p->timing_resets; }
static int stop_stub(void *renderer) { (void)renderer; return 0; }
/* METHODS */
int main(void) {
    OH_AudioRenderer r={.state=AUDIOSTREAM_STATE_PREPARED};
    struct priv p={.renderer=&r, .timestamp_valid=true};
    struct ao a={.priv=&p};
    assert(!pthread_mutex_init(&p.timing_lock,NULL));
    assert(!pthread_cond_init(&p.timing_wakeup,NULL));
    p.recovery_token=mp_host_audio_begin(mp_host_generation());
    assert(p.recovery_token && mp_host_audio_publish(p.recovery_token,stop_stub,&r));
    start(&a); assert(r.starts==1);
    assert(set_pause(&a,true)); assert(r.pauses==1 && r.state==AUDIOSTREAM_STATE_PAUSED);
    reset(&a); // 已暂停时 seek/reopen。旧实现重现 Pause(PAUSED)。
    assert(r.invalid==0 && "reset must not call Pause again in PAUSED");
    assert(r.pauses==1 && r.flushes==1 && p.timing_resets==1);
    assert(set_pause(&a,true)); assert(r.pauses==1);
    assert(set_pause(&a,false)); assert(r.starts==2 && !p.timestamp_valid);
    reset(&a); assert(r.pauses==2 && r.state==AUDIOSTREAM_STATE_PAUSED);
    for (size_t i=0; i<4; ++i) {
        const OH_AudioStream_State states[]={AUDIOSTREAM_STATE_NEW,AUDIOSTREAM_STATE_PREPARED,
                                             AUDIOSTREAM_STATE_STOPPED,AUDIOSTREAM_STATE_RELEASED};
        r.state=states[i]; assert(set_pause(&a,true)); reset(&a);
        assert(r.pauses==2 && r.state==states[i]);
    }
    r.state=AUDIOSTREAM_STATE_RUNNING;
    r.fail_query=true; assert(!set_pause(&a,true)); reset(&a);
    assert(r.pauses==2 && r.flushes==7 && p.timing_resets==7);
    const int before_resume=r.queries;
    assert(set_pause(&a,false)); assert(r.starts==3 && r.queries==before_resume);
    r.fail_query=false; r.fail_pause=true;
    assert(!set_pause(&a,true)); assert(r.pauses==3); // 不吞掉真实平台错误、不重试。
    mp_host_retire_all();
    const int before_retired=r.queries;
    assert(!set_pause(&a,true)); reset(&a); start(&a);
    assert(r.queries==before_retired && r.flushes==7 && r.starts==3 && r.invalid==0);
    assert(!pthread_cond_destroy(&p.timing_wakeup));
    assert(!pthread_mutex_destroy(&p.timing_lock));
}
'''.replace('/* METHODS */','\n'.join(function(name) for name in ('pause_if_running','reset','set_pause','start')))
with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    target = folder/'audio-pause'
    (folder/'test.c').write_text(code)
    subprocess.run(['clang','-std=c11','-pthread','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-I'+str(ROOT/'native/mpv'),folder/'test.c',ROOT/'native/mpv/host_recovery.c','-o',target],check=True)
    result = subprocess.run([target],cwd=folder,text=True,capture_output=True,timeout=5)
    if len(sys.argv) == 3 and sys.argv[2] == '--expect-legacy':
        if not result.returncode or 'reset must not call Pause again in PAUSED' not in result.stderr:
            raise SystemExit('未能从旧源码复现预期的重复 Pause：'+result.stderr)
        print('RED：交付旧源码 set_pause(true) 后 reset 仍向 PAUSED 调用 Pause')
    else:
        if result.returncode:
            raise SystemExit(result.stderr or str(result.returncode))
        print('GREEN：RUNNING 才调用 Pause；Flush、Start、时钟重置与退休门禁保留')
