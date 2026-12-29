#!/usr/bin/env python3
"""在隔离 worktree 上检查候选源码补丁，编译并运行宿主可移植部分。禁止目标安装或正式声明。"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
from contextlib import contextmanager

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "native/config/dolby-vision-next.lock.json"


def run(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args], text=True, timeout=90).strip()


def verify_checkout(root, commit):
    if run(root, "rev-parse", "HEAD") != commit:
        raise ValueError("实际源码提交不符")
    if run(root, "status", "--porcelain"):
        raise ValueError("预检要求清洁的锁定源码")



@contextmanager
def scratch_worktree(repo, commit):
    with tempfile.TemporaryDirectory(prefix="dv-source-check-") as temp:
        work = Path(temp) / "source"
        run(repo, "worktree", "add", "--detach", str(work), commit)
        try:
            yield work, Path(temp)
        finally:
            run(repo, "worktree", "remove", "--force", str(work))


def apply(root, patch):
    run(root, "apply", "--check", str(patch))
    run(root, "apply", str(patch))


def verify_external_yuv(mpv, libpl):
    # These are the exact private fields consumed by the OHOS import code.
    # Source compatibility is necessary but is not a GPU/NativeBuffer test.
    vulkan = (libpl / "src/include/libplacebo/vulkan.h").read_text()
    opengl = (libpl / "src/include/libplacebo/opengl.h").read_text()
    gpu = (libpl / "src/include/libplacebo/gpu.h").read_text()
    consumer = (mpv / "video/out/hwdec/hwdec_ohcodec_pl.c").read_text()
    vo = (mpv / "video/out/vo_gpu_next.c").read_text()
    for field in ("pl_format", "image_view", "sampler"):
        if field not in vulkan or "." + field not in consumer:
            raise ValueError("OHOS Vulkan wrapper 字段缺失: " + field)
    if "sampler_type" not in opengl or "PL_SAMPLER_EXTERNAL_YUV" not in gpu or "PL_SAMPLER_EXTERNAL_YUV" not in vo:
        raise ValueError("OHOS external-YUV OpenGL 合同缺失")
    if "hwdec_acquire_el" not in vo or "hwdec_release_el" not in vo:
        raise ValueError("上游 FEL 独立 EL mapper 丢失")


def host_compile(mpv, temp):
    binary = temp / "dv-host"
    terminal = mpv / "video/out/hwdec"
    subprocess.run(["cc", "-std=c11", "-O2", "-pthread", "-I" + str(mpv),
        "-I" + str(mpv / "include"), str(terminal / "ohcodec_terminal.c"),
        str(terminal / "ohcodec_terminal_api.c"), str(mpv / "common/host_recovery.c"),
        str(ROOT / "native/tests/dolby-vision-port-host.test.c"), "-o", str(binary)],
        check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=10)
    # The historical behavior tests compile against the actual patched sources, not Player mocks.
    for case, scenarios, needs_terminal in (
        ("fault-snapshot", ("known", "unknown"), True),
        ("audio-capacity", ("quiescent", "unknown"), False),
    ):
        binary = temp / case
        files = [mpv / "common/host_recovery.c"]
        if needs_terminal:
            files += [terminal / "ohcodec_terminal.c", terminal / "ohcodec_terminal_api.c"]
        subprocess.run(["cc", "-std=gnu11", "-O2", "-pthread", "-I" + str(mpv),
            "-I" + str(mpv / "include"), "-I" + str(mpv / "common"),
            "-I" + str(terminal), *map(str, files),
            str(ROOT / ("native/tests/host-survival/" + case + ".test.c")), "-o", str(binary)],
            check=True, timeout=60)
        for scenario in scenarios:
            subprocess.run([str(binary), scenario], check=True, timeout=15)
    for source in ("host_recovery.c", "host_recovery.h", "host_recovery_api.h"):
        if (mpv / "common" / source).read_bytes() != (ROOT / "native/mpv" / source).read_bytes():
            raise ValueError("preserve-host source diverged from the versioned implementation: " + source)

def main():
    opts = argparse.ArgumentParser(description=__doc__)
    opts.add_argument("--mpv", type=Path, required=True)
    opts.add_argument("--libplacebo", type=Path, required=True)
    opts.add_argument("--ohos-builder", type=Path, required=True)
    opts.add_argument("--vulkan-headers", type=Path, required=True)
    opts.add_argument("--vendor-vulkan-headers", type=Path, required=True)
    args = opts.parse_args()
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    sources = lock["sources"]
    patches = lock["initialPorts"]
    for root, key in ((args.mpv, "mpv"), (args.libplacebo, "libplacebo"), (args.ohos_builder, "ohosLibplaceboPatch"), (args.vulkan_headers, "vulkanHeaders"), (args.vendor_vulkan_headers, "legacyOhVulkanHeaders")):
        verify_checkout(root, sources[key]["commit"])
    builder = sources["ohosLibplaceboPatch"]
    blob = run(args.ohos_builder, "rev-parse", "HEAD:" + builder["path"])
    libpl_patch = ROOT / patches["libplacebo"]
    if blob != builder["gitBlob"] or libpl_patch.read_bytes() != (args.ohos_builder / builder["path"]).read_bytes():
        raise ValueError("libplacebo 初始补丁与锁定原始内容不符")
    # Use detached worktrees: the supplied repositories stay unchanged.
    with scratch_worktree(args.mpv, sources["mpv"]["commit"]) as (mpv, temp):
        with scratch_worktree(args.libplacebo, sources["libplacebo"]["commit"]) as (libpl, _):
            apply(mpv, ROOT / patches["mpv"])
            apply(mpv, ROOT / patches["mpvLifecycle"])
            apply(mpv, ROOT / patches["mpvVulkanCompat"])
            apply(mpv, ROOT / patches["mpvHostRecovery"])
            apply(mpv, ROOT / patches["mpvDVObservation"])
            apply(mpv, ROOT / patches["mpvOHCodecRetry"])
            apply(mpv, ROOT / patches["mpvOHCodecP7Scope"])
            apply(mpv, ROOT / patches["mpvOHCodecEofPerf"])
            apply(mpv, ROOT / patches["mpvPerfSegments"])
            apply(mpv, ROOT / patches["mpvMELUnusedELUpload"])
            apply(mpv, ROOT / patches["mpvFELUploadObservation"])
            old_vo = (mpv / "video/out/vo_gpu_next.c").read_text()
            apply(mpv, ROOT / patches["mpvFELTextureReuse"])
            apply(mpv, ROOT / patches["mpvHardwareOutputObservation"])
            before_pack_vo = (mpv / "video/out/vo_gpu_next.c").read_text()
            apply(mpv, ROOT / patches["mpvFELChromaInterleave"])
            apply(mpv, ROOT / patches["mpvDVOutputObservation"])
            apply(libpl, libpl_patch)
            apply(libpl, ROOT / patches["libplaceboDVObservation"])
            apply(libpl, ROOT / patches["libplaceboPerfSegments"])
            verify_external_yuv(mpv, libpl)
            host_compile(mpv, temp)
            # Compile the actual guard, not a duplicate of its predicate. Confirm
            # it gates only EL setup after effective BL frame representation.
            vo_mel = (mpv / "video/out/vo_gpu_next.c").read_text()
            begin = vo_mel.index("static bool map_enhancement_layer_for_render(")
            finish = vo_mel.index("\n}", begin) + 2
            (temp / "mel_upload_guard.inc").write_text(vo_mel[begin:finish])
            map_begin = vo_mel.index("static bool map_frame(", finish)
            map_end = vo_mel.index("static void unmap_frame(", map_begin)
            map_source = vo_mel[map_begin:map_end]
            if not (map_source.index(".repr = par.repr") <
                    map_source.index("bool map_el = map_enhancement_layer_for_render(mpi, frame)") <
                    map_source.index("if (map_el)") <
                    map_source.index("upload_planes_sw(vo, gpu, el,")):
                raise ValueError("MEL guard must precede actual EL upload after effective BL metadata")
            lp_render = (libpl / "src/renderer.c").read_text()
            if "image->repr.dovi->nlq_active" not in lp_render or "pass->img.repr.dovi->nlq_active" not in lp_render:
                raise ValueError("LP actual EL acquire/sample predicate changed")
            binary = temp / "mel-upload-guard"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I" + str(temp), str(ROOT / "native/tests/mel-unused-el-upload.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=5)
            subprocess.run(["python3", str(ROOT / "native/tests/hw-output-observation.test.py"),
                "--mpv", str(mpv)], check=True, timeout=60)
            subprocess.run(["python3", str(ROOT / "native/tests/track-metadata.test.py")],
                check=True, timeout=60)
            binary = temp / "dv-observation"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I" + str(mpv), str(ROOT / "native/tests/dolby-vision-observation.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)
            # Compile the real wrapper implementation from this patched source
            # with independently instrumented pin/decoder doubles. The timer
            # uses actual pthreads and monotonic time.
            wrapper = (mpv / "filters/f_decoder_wrapper.c").read_text()
            begin = wrapper.index("static void schedule_lavc_retry(")
            (temp / "lavc_retry_extract.inc").write_text(wrapper[begin:])
            binary = temp / "ohcodec-retry"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-pthread", "-I" + str(mpv), "-I" + str(temp),
                str(ROOT / "native/tests/ohcodec-cooperative-retry.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)
            # Compile actual P7 scope and negotiation functions from this
            # patched tree with explicit demux/AVOption/timer doubles.
            sh = (mpv / "demux/stheader.h").read_text()
            start = sh.index("static inline struct sh_stream *sh_stream_dependent_sibling")
            sibling = sh[start:sh.index("\nstruct mp_codec_params", start)]
            start = sh.index("static inline bool mp_sh_stream_is_dovi_p7_pair_base")
            scope = sh[start:sh.index("\n#endif", start)]
            (temp / "p7_scope_extract.inc").write_text(sibling + "\n" + scope)
            vd = (mpv / "video/decode/vd_lavc.c").read_text()
            start = vd.index("static bool configure_ohcodec_retry(")
            (temp / "p7_negotiation_extract.inc").write_text(vd[start:vd.index("\n#endif", start)])
            # Both queued and non-queued paths share p->decf. Its explicit
            # scope is set before decoder creation under that parent.
            if ("mp_sh_stream_is_dovi_p7_pair_base(src)" not in wrapper or
                "p->decf->stream_info = &p->stream_info;" not in wrapper or
                "driver->create(p->decf, p->codec" not in wrapper or
                "ctx->cooperative_p7_bl = info->ohcodec_cooperative_p7_bl;" not in vd or
                vd.index("configure_ohcodec_retry(vd, avctx)") > vd.index("avcodec_open2(avctx, lavc_codec, NULL)")):
                raise ValueError("P7 scope must be assigned before actual decoder open")
            binary = temp / "ohcodec-p7-scope"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I" + str(temp), str(ROOT / "native/tests/ohcodec-p7-scope.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)
            binary = temp / "vidall-perf-observation"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I" + str(mpv), str(ROOT / "native/tests/vidall-perf-observation.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)
            # Explicit session flag default-off and typed creation gate; never set on a default session.
            options = (mpv / "options/options.c").read_text()
            if ('{"vidall-perf-observation", OPT_BOOL(vidall_perf_observation)}' not in options or
                ".vidall_perf_observation = true" in options):
                raise ValueError("diagnostic option not default-off")
            # Raw AVFrame and wrapper delivery must be independently observed.
            if not (vd.index("int ret = avcodec_receive_frame(avctx, ctx->pic)") <
                    vd.index("mp_vidall_perf_frame(&ctx->perf_avframe") <
                    vd.index("struct mp_image *mpi = mp_image_from_av_frame(ctx->pic)") <
                    vd.index("mp_vidall_perf_frame(&ctx->perf_delivery")):
                raise ValueError("diagnostic decoder boundary moved")
            # Compile actual scope implementation, private helper, monotonic clock
            # and MPV formatting code. Stub only unrelated public types/configuration.
            header = (libpl / "src/include/libplacebo/renderer.h").read_text()
            start = header.index("struct pl_vidall_perf_time {")
            end = header.index("// Thread-safety", start)
            (temp / "libplacebo").mkdir(exist_ok=True)
            (temp / "libplacebo/renderer.h").write_text(
                "#pragma once\n#include <stdint.h>\n#define PL_API\n" + header[start:end])
            (temp / "vidall_perf.h").write_bytes((libpl / "src/vidall_perf.h").read_bytes())
            (temp / "pl_clock.h").write_bytes((libpl / "src/pl_clock.h").read_bytes())
            (temp / "os.h").write_text("/* host Linux configuration fixture */\n")
            lp_renderer = (libpl / "src/renderer.c").read_text()
            start = lp_renderer.index("static _Thread_local struct pl_vidall_perf_scope")
            end = lp_renderer.index("struct cached_frame {", start)
            (temp / "perf2_scope.inc").write_text(lp_renderer[start:end])
            gpu_next = (mpv / "video/out/vo_gpu_next.c").read_text()
            start = gpu_next.index("struct mp_vidall_perf_segments {")
            end = gpu_next.index("struct priv {", start)
            (temp / "perf2_segments.inc").write_text(gpu_next[start:end])
            start = gpu_next.index("#define VIDALL_TIME_FMT")
            end = gpu_next.index("#undef VIDALL_LP_TIME_ARGS", start)
            end = gpu_next.index("\n", end)
            summary = gpu_next[start:end] + "\n"
            v3 = summary.index("static void gpu_el_upload_summary(")
            undef = summary.index("#undef VIDALL_TIME_FMT", v3)
            macros_end = summary.index("static void gpu_perf_segments_summary(")
            (temp / "perf2_summary.inc").write_text(summary[:v3] + summary[undef:])
            (temp / "fel_summary.inc").write_text(summary[:macros_end] + summary[v3:])
            # Exact source-only upload/destroy gates: no new callback or wait.
            upload = gpu_next[gpu_next.index("static bool upload_planes_sw("):gpu_next.index("static bool map_enhancement_layer_for_render(")]
            if not (upload.index("mp_el_plane_begin(") < upload.index("pl_upload_plane(") <
                    upload.index("mp_el_plane_end(") < upload.index("while (pl_buf_poll(")) or upload.count("pl_buf_poll(") != 1:
                raise ValueError("EL measurement must surround the existing upload and direct wait")
            if ("upload_planes_sw(vo, gpu, mpi, frame, tex, NULL, NULL, false, PL_CHROMA_UNKNOWN)" not in gpu_next or
                "upload_planes_sw(vo, gpu, el, &fp->el_frame, fp->el_tex," not in gpu_next or
                'gpu_el_upload_summary(vo, "destroy-final")' not in gpu_next or
                "gpu_upload_completion=unavailable" not in gpu_next):
                raise ValueError("EL-only/default-off/final queue release observation contract missing")
            binary = temp / "fel-upload-observation"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wformat=2",
                "-I" + str(temp), "-I" + str(mpv), str(ROOT / "native/tests/fel-upload-observation.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=5)
            # Reuse no longer allocates every mapped EL plane, but ownership
            # may move only at libplacebo's final queue unmap. It must still
            # call the identical full upload, with the existing callbacks.
            queue_source = (libpl / "src/utils/frame_queue.c").read_text()
            deref = queue_source[queue_source.index("static void entry_deref("):queue_source.index("static struct entry *entry_ref(")]
            if not (deref.index("!pl_rc_deref(&entry->rc)") < deref.index("entry->src.unmap(") < deref.index("recycle_cache(")):
                raise ValueError("LP final queue reference/reuse contract changed")
            if any(gpu_next.count(call) != old_vo.count(call) for call in ("pl_gpu_finish(", "pl_tex_poll(", "pl_buf_poll(", "pl_gpu_flush(", "mp_image_new_ref(mpi)", "data[n].callback = talloc_free")):
                raise ValueError("pool changed wait, flush or source callback ownership")
            if not (upload.index("mp_el_pool_take(") < upload.index("mp_el_plane_begin(") < upload.index("pl_upload_plane(")) or "pool_frame && data[n].buf" not in upload:
                raise ValueError("pool must reuse only the existing full host upload")
            unmap = gpu_next[gpu_next.index("static void unmap_frame("):gpu_next.index("static void discard_frame(")]
            if ("fp->el_pool_recyclable" not in unmap or "mp_el_pool_put(" not in unmap or
                "pl_tex_invalidate(gpu, released)" not in unmap or
                "destroy_el_texture(p, &fp->el_tex[i])" not in unmap or
                gpu_next.count("mp_el_pool_put(") != 1 or "fp->el_pool_recyclable &= el_ok;" not in gpu_next or
                "frame->repr.dovi && frame->repr.dovi->nlq_active" not in gpu_next):
                raise ValueError("only fully successful residual-bearing software EL final unmap may recycle")
            reset = gpu_next[gpu_next.index("static void reset_queue_and_el_pool("):gpu_next.index("static void unmap_frame(")]
            if not (reset.index("mp_el_pool_retire(") < reset.index("pl_queue_reset(") < reset.index("clear_el_pool(")) or gpu_next.count("pl_queue_reset(") != 1:
                raise ValueError("queue retirement must fence prior callbacks before cache purge")
            destroy = gpu_next[gpu_next.index("static void uninit("):gpu_next.index("static void load_hwdec_api(")]
            if not (destroy.index("p->el_pool.enabled = false") < destroy.index("pl_queue_destroy(") < destroy.index("clear_el_pool(") < destroy.index('gpu_el_upload_summary(vo, "destroy-final")')):
                raise ValueError("destroy must drain and disable recycling first")
            if not all(x in gpu_next for x in ("mp_el_pool_bind(&p->el_pool, mpi->host_session_id,",
                "mpi->host_load_generation);", "p->el_pool.enabled = pl_vulkan_get(p->gpu) != NULL;",
                "case VOCTRL_RESET:\n        mp_el_pool_retire(&p->el_pool);\n        clear_el_pool(p);")):
                raise ValueError("session/surface VO ownership fence missing")
            pool_stub = temp / "el_pool_stub/libplacebo"
            pool_stub.mkdir(parents=True)
            (pool_stub / "gpu.h").write_text("#pragma once\n#include <stdbool.h>\n#include <stddef.h>\n#define PL_FMT_CAP_BLITTABLE 16\nenum pl_sampler_type {PL_SAMPLER_NORMAL, PL_SAMPLER_EXTERNAL};\ntypedef const struct pl_fmt_t *pl_fmt;\nstruct pl_fmt_t {int internal_size,caps;};\ntypedef const struct pl_tex_t *pl_tex;\nstruct pl_tex_t {\n    struct {int w,h,d; pl_fmt format; bool sampleable,host_writable,blit_src;\n            unsigned import_handle,export_handle;} params;\n    pl_tex parent;\n    enum pl_sampler_type sampler_type;\n};\n")
            binary = temp / "fel-texture-reuse"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I" + str(pool_stub.parent), "-I" + str(mpv),
                str(ROOT / "native/tests/fel-texture-reuse.test.c"), "-o", str(binary)],
                check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=5)
            # Compile the exact new VO helper and the existing actual planar
            # uploader in one host fixture, exercising both success and fallback.
            pack = gpu_next[gpu_next.index("static bool el_pack_exact_fmt("):gpu_next.index("static bool map_enhancement_layer_for_render(")]
            packed = pack[pack.index("static enum el_pack_result upload_el_packed_chroma("):pack.index("static bool upload_planes_sw(")]
            if not (packed.index("el_pack_exact_render_params(") < packed.index("el_pack_exact_planar(") <
                    packed.index("mp_el_pack_acquire(") < packed.index("mp_el_pack_uv16(") <
                    packed.index("packed.callback = mp_el_pack_release") < packed.index("pl_upload_plane(") <
                    packed.index("mp_el_pack_quarantine(") < packed.index("destroy_el_texture(") <
                    packed.index("pl_gpu_is_failed(") < packed.index("frame->num_planes = 2")):
                raise ValueError("FEL pack preconditions, callback quarantine or complete-upload gate missing")
            if not ("if (n == 1 && allow_pack && pool_frame && pool_frame->el_pool_recyclable)" in upload and
                    "if (result == EL_PACK_SUCCESS)" in upload and "if (result == EL_PACK_FATAL)" in upload and
                    "data[n].callback = talloc_free" in upload and "mp_image_new_ref(mpi)" in upload and
                    "el_perf, fp, allow_pack, el_par.chroma_location)" in gpu_next and
                    "frame->repr.dovi && frame->repr.dovi->nlq_active" in gpu_next):
                raise ValueError("packed path escaped known active software EL or planar fallback")
            if any(gpu_next.count(call) != before_pack_vo.count(call) for call in
                   ("pl_gpu_finish(", "pl_gpu_flush(", "pl_buf_poll(", "pl_tex_poll(", "mp_image_new_ref(mpi)", "data[n].callback = talloc_free")):
                raise ValueError("FEL packing added a wait/flush or changed original source callbacks")
            if not (destroy.index("pl_gpu_finish(") < destroy.index("gpu_ctx_destroy(") <
                    destroy.index("mp_el_pack_pool_destroy_after_gpu(")):
                raise ValueError("scratch leases may be released only after ordinary GPU teardown")
            lp_fbo = lp_render[lp_render.index("static void find_fbo_format("):lp_render.index("static void info_callback(")]
            if not all(x in lp_fbo for x in ("{PL_FMT_FLOAT, 16, PL_FMT_CAP_LINEAR}",
                "PL_FMT_CAP_RENDERABLE | configs[i].caps", "configs[i].depth, 0, fmt->caps")):
                raise ValueError("locked LP intermediate precision selection changed")
            pack_stub = temp / "el_pack_stub/libplacebo"
            pack_stub.mkdir(parents=True)
            (pack_stub / "gpu.h").write_text("#pragma once\n#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\nenum pl_fmt_type {PL_FMT_UNORM=1, PL_FMT_UINT=2, PL_FMT_FLOAT=3};\n#define PL_FMT_CAP_SAMPLEABLE 1\n#define PL_FMT_CAP_LINEAR 2\n#define PL_FMT_CAP_BLITTABLE 16\n#define PL_FMT_CAP_RENDERABLE 32\n#define PL_FMT_CAP_STORABLE 64\nenum pl_sampler_type {PL_SAMPLER_NORMAL, PL_SAMPLER_EXTERNAL};\ntypedef const struct pl_fmt_t *pl_fmt;\nstruct pl_fmt_t { enum pl_fmt_type type; int num_components, num_planes; bool opaque,emulated;\n    size_t internal_size,texel_size,texel_align; int caps,host_bits[4],component_depth[4],sample_order[4]; };\ntypedef const struct pl_tex_t *pl_tex;\nstruct pl_tex_t {\n    struct {int w,h,d; pl_fmt format; bool sampleable,host_writable,blit_src;\n            unsigned import_handle,export_handle;} params;\n    pl_tex parent;\n    enum pl_sampler_type sampler_type;\n};\ntypedef struct fake_gpu *pl_gpu;\nstruct fake_gpu {struct {bool callbacks;} limits; bool failed;};\ntypedef struct fake_buf *pl_buf;\nstruct fake_buf {uint8_t *data;};\n")
            (temp / "el_pack_vo.inc").write_text(pack)
            binary = temp / "fel-chroma-interleave"
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I" + str(pack_stub.parent), "-I" + str(temp), "-I" + str(mpv),
                str(ROOT / "native/tests/fel-chroma-interleave.test.c"), "-o", str(binary)],
                check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=5)
            draw = gpu_next[gpu_next.index("static bool draw_frame("):gpu_next.index("static void dv_render_summary(")]
            if not (draw.index("mp_el_pool_bind(&p->el_pool") <
                    draw.index("fp->hw_output_frame_id = id") <
                    draw.index("fp->hw_output_token = mp_hw_output_queue_stamp(frame->hw_output_token,") <
                    draw.index("pl_queue_push(") <
                    draw.index("mp_hw_output_queued_current(fp->hw_output_token, frame->hw_output_token,") <
                    draw.index("pl_render_image_mix(")):
                raise ValueError("cumulative admission must preserve both independent texture pool and hardware epochs")
            if "mpvFELChromaInterleave" not in patches or "mp_el_pack_uv16(" not in gpu_next:
                raise ValueError("independent packed chroma candidate is missing its exact new helper")

            if (draw.count("pl_vidall_perf_swap_scope(&p->perf_segments.lp)") != 1 or
                draw.count("pl_vidall_perf_swap_scope(perf_previous)") != 2 or
                draw.count("return VO_") != 2 or
                "if (p->perf_observation) pl_vidall_perf_swap_scope(perf_previous);\n        return VO_FALSE;" not in draw or
                "p->perf_segments = (struct mp_vidall_perf_segments){0};" not in gpu_next):
                raise ValueError("diagnostic scope must restore on both returns and reset")
            swap = (libpl / "src/vulkan/swapchain.c").read_text()
            if ("perf->maintenance_feature_observations += p->has_swapchain_maintenance1;" not in swap or
                "perf->last_image_count = p->current->vkimages.num;" not in swap or
                "VkResult res = vk->AcquireNextImageKHR" not in swap or
                "pl_vidall_perf_elapsed(&perf->acquire" not in swap or
                "vk->WaitForFences(vk->dev, 1, pfence" not in swap or
                "pl_vidall_perf_elapsed(&perf->present_fence" not in swap):
                raise ValueError("actual Vulkan acquire/fence capability/timing missing")
            dispatch = (libpl / "src/dispatch.c").read_text()
            if not (dispatch.index("for (uint64_t ts; (ts = pl_timer_query") <
                    dispatch.index("pl_vidall_perf_add(&perf->gpu_samples, ts)") <
                    dispatch.index("pass->samples[pass->ts_idx] = ts")):
                raise ValueError("GPU samples must come from actual newly returned timer queries")
            colorspace_perf = (libpl / "src/shaders/colorspace.c").read_text()
            start = colorspace_perf.index("static void update_peak_buf(")
            peak = colorspace_perf[start:colorspace_perf.index("\n}", start)]
            if not (peak.index("pl_clock_t perf_start") < peak.index("pl_buf_read(") <
                    peak.index("pl_vidall_perf_elapsed(&perf->peak_readback")):
                raise ValueError("peak readback timing no longer surrounds actual read")
            # Compile the actual candidate readback branch prefix (before smoothing)
            # and native static metadata projection, with controlled I/O doubles.
            prefix = peak[:peak.index("    if (ok && data.frame_wg_count[0] > 0)")]
            (temp / "peak_timing.inc").write_text(prefix + "\n}\n")
            native_color = (mpv / "video/out/ohos_common.c").read_text()
            begin = native_color.index("static OH_NativeBuffer_StaticMetadata get_static_metadata(")
            finish = native_color.index("\n}", begin) + 2
            (temp / "peak_static_metadata.inc").write_text(native_color[begin:finish])
            binary = temp / "peak-timing-test"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-I" + str(temp), str(ROOT / "native/tests/hdr-peak-timing.test.c"),
                "-o", str(binary)], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=5)
            pass_src = (libpl / "src/vulkan/gpu_pass.c").read_text()
            if ("perf->spirv_cache_hits++" not in pass_src or "perf->pipeline_cache_hits++" not in pass_src or
                not (pass_src.index("pl_str spirv = pl_spirv_compile_glsl") <
                    pass_src.index("pl_vidall_perf_elapsed(&perf->spirv_compile"))):
                raise ValueError("actual SPIR-V cache/compiler evidence missing")
            binary = temp / "vidall-perf-segments"
            subprocess.run(["cc", "-D_GNU_SOURCE", "-std=c11", "-O2", "-pthread", "-Wall", "-Wextra",
                "-Werror", "-Wformat=2", "-I" + str(temp), "-I" + str(mpv),
                str(ROOT / "native/tests/vidall-perf-segments.test.c"), "-o", str(binary)],
                check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=10)
            # Actual shared link visibility test; exact declarations/definitions
            # compiled across two TUs, with default compiler visibility. The red
            # mutant removes only the explicit hidden attributes. The public
            # probe must remain callable, helper dynsyms must be absent in green.
            hidden_attribute = '__attribute__((visibility("hidden")))'
            shared_sources = ("libplacebo/renderer.h", "vidall_perf.h", "perf2_scope.inc",
                              "pl_clock.h", "os.h")
            helpers = {"pl_vidall_perf_swap_scope", "pl_vidall_perf_current"}
            for mutant in (False, True):
                directory = temp / ("visibility-red" if mutant else "visibility-green")
                directory.mkdir()
                for name in shared_sources:
                    dest = directory / name
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    source = (temp / name).read_text()
                    if mutant:
                        source = source.replace(hidden_attribute, "")
                    dest.write_text(source)
                (directory / "scope.c").write_text(
                    '#include "vidall_perf.h"\n#include "perf2_scope.inc"\n')
                (directory / "consumer.c").write_text(
                    '#include "vidall_perf.h"\n'
                    'int vidall_perf_scope_probe(void) {\n'
                    ' struct pl_vidall_perf_scope local = {0};\n'
                    ' if (pl_vidall_perf_swap_scope(&local) || pl_vidall_perf_current() != &local) return 1;\n'
                    ' return pl_vidall_perf_swap_scope(0) != &local || pl_vidall_perf_current() != 0;\n}\n')
                shared = directory / "libperf2visibility.so"
                subprocess.run(["cc", "-D_GNU_SOURCE", "-std=c11", "-fPIC", "-shared",
                    "-fvisibility=default", "-Wl,--no-undefined", "-I" + str(directory),
                    str(directory / "scope.c"), str(directory / "consumer.c"), "-o", str(shared)],
                    check=True, timeout=60)
                dyn = subprocess.check_output(["nm", "-D", str(shared)], text=True, timeout=10)
                names = {line.split()[-1].split("@")[0] for line in dyn.splitlines() if line.split()}
                if "vidall_perf_scope_probe" not in names or (helpers & names) != (helpers if mutant else set()):
                    raise ValueError("private helper shared-link dynsym visibility contract failed")
                (directory / "main.c").write_text(
                    'int vidall_perf_scope_probe(void);\nint main(void) { return vidall_perf_scope_probe(); }\n')
                caller = directory / "probe"
                subprocess.run(["cc", str(directory / "main.c"), "-L" + str(directory),
                    "-lperf2visibility", "-Wl,-rpath," + str(directory), "-o", str(caller)],
                    check=True, timeout=60)
                subprocess.run([str(caller)], check=True, timeout=10)
            print("PASS exact helper shared link: visibility red leaks both, hidden green leaks none, external probe callable")
            # Both marker labels must originate in the exact libplacebo shader source.
            colorspace = (libpl / "src/shaders/colorspace.c").read_text()
            for marker in ("vidall-dovi-reshape", "vidall-dovi-fel-nlq"):
                if colorspace.count('sh_describe(sh, "' + marker + '");') != 1:
                    raise ValueError("missing unique DV shader marker: " + marker)
            for header_root in (args.vulkan_headers, args.vendor_vulkan_headers):
                binary = temp / "vk-ohos-headers-test"
                subprocess.run(["cc", "-std=c11", "-Werror", "-I" + str(mpv),
                    "-I" + str(header_root / "include"),
                    str(ROOT / "native/tests/dolby-vision-vulkan-headers.test.c"),
                    "-o", str(binary)], check=True, timeout=60)
                subprocess.run([str(binary)], check=True, timeout=5)
    verify_checkout(args.mpv, sources["mpv"]["commit"])
    verify_checkout(args.libplacebo, sources["libplacebo"]["commit"])
    print(json.dumps({"sourcePatchApplyCheckPassed": True, "lifecyclePatchApplyCheckPassed": True,
        "externalYuvSourceContractPassed": True, "hostTerminalAndDrainPairVerified": True,
        "legacyAndKhronosVulkanHeaderCompileVerified": True,
        "hostRecoveryAudioAndFaultSnapshotVerified": True,
        "hostPairDecisionAndDispatchSubmitEvidenceVerified": True,
        "hostCooperativeRetryWrapperAndMonotonicTimerVerified": True,
        "hostP7DependentScopeAndActualNegotiationVerified": True,
        "hostEofOnlyRetryAndPerfAggregateVerified": True,
        "hostPerfSegmentsTLSAndSummaryVerified": True,
        "hostPerfPrivateSharedLinkVisibilityVerified": True,
        "hostMELUnusedELGuardVerified": True,
        "hostFELUploadObservationVerified": True,
        "hostFELTextureReuseOwnershipVerified": True,
        "hostFELChromaInterleaveVerified": True,
        "hostHardwareOutputObservationVerified": True,
        "hostDolbyVisionOutputObservationVerified": True,
        "mpv": sources["mpv"]["commit"], "libplacebo": sources["libplacebo"]["commit"],
        "targetCompileVerified": False, "phase28To31TargetPortVerified": False,
        "devicePlaybackVerified": False, "formalArtifactAllowed": False}, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
