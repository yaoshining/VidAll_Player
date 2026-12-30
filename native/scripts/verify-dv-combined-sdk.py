#!/usr/bin/env python3
"""独立消费新八库候选：复核真实哈希、ABI、符号及依赖闭包。不替换正式 HAR。"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path, PurePosixPath
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "native/config/dolby-vision-next.lock.json"
# Reuse only shared deterministic path and ELF validation helpers.
spec = importlib.util.spec_from_file_location("ffmpeg_sdk", ROOT / "native/scripts/verify-ffmpeg9-sdk.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)

TERMINAL = {"mpv_ohcodec_terminal_api_version", "mpv_ohcodec_terminal_register",
            "mpv_ohcodec_terminal_enable", "mpv_ohcodec_terminal_snapshot"}
RECOVERY = {"mpv_host_recovery_api_version", "mpv_host_recovery_generation",
            "mpv_host_recovery_audio_pending", "mpv_host_recovery_stop_audio",
            "mpv_host_loadfile_async", "mpv_host_fault_snapshot"}
RECOVERY_HEADER = "include/mpv/host_recovery_api.h"
RECOVERY_ABI = 0x00020000
HISTORICAL_PUBLIC_BLOB = "4dd4e69da6c7f93535a0f5e2763185c6cfc30aee"
HISTORICAL_PUBLIC_COUNT = 64
HW_OUTPUT_EXPORTS = {"mpv_host_hw_output_control_v1", "mpv_host_hw_output_snapshot_v1"}
HW_OUTPUT_HEADER = "include/mpv/host_hw_output_api.h"
DV_OUTPUT_EXPORT = "mpv_host_dv_output_snapshot_v1"
DV_OUTPUT_HEADER = "include/mpv/host_dv_output_api.h"
HW_OUTPUT_HEADER_GIT_BLOB = "9d1b274a667ea043b204baa407320ab1b24a1510"
HW_OUTPUT_HEADER_SHA256 = "be5018e2197687e65dfe160bd616045d775bd5b5633229094df8ebdb0dd2f56e"

def check_recovery_exports(exports):
    missing = RECOVERY - {sym.split("@")[0] for sym in exports}
    if missing:
        raise ValueError("preserve-host recovery exports missing: " + ", ".join(sorted(missing)))

def historical_public_exports():
    report = (ROOT / "release/inputs/phase30-host-recovery/host-recovery-static-validation.json").read_bytes()
    git_blob = hashlib.sha1(b"blob " + str(len(report)).encode() + b"\0" + report).hexdigest()
    if git_blob != HISTORICAL_PUBLIC_BLOB:
        raise ValueError("historical public ABI baseline changed")
    names = set(json.loads(report)["api"]["publicSymbols"])
    if len(names) != HISTORICAL_PUBLIC_COUNT or not RECOVERY | TERMINAL <= names:
        raise ValueError("historical public ABI baseline incomplete")
    return names


def check_private_perf_dynsym(symbols, library):
    leaked = {sym.split("@")[0] for sym in symbols if sym.split("@")[0].startswith(("pl_vidall_perf_", "mp_el_", "mp_hw_output_", "mp_dv_output_"))}
    if leaked:
        raise ValueError("private libplacebo performance dynsym leaked: " + library + ": " + ", ".join(sorted(leaked)))


def check_public_exports(exports):
    names = {sym.split("@")[0] for sym in exports}
    check_recovery_exports(names)
    missing = historical_public_exports() - names
    if missing:
        raise ValueError("historical public exports missing: " + ", ".join(sorted(missing)))
    leaked = {name for name in names if name.startswith(("mp_host_", "mp_ohcodec_terminal_", "pl_vidall_perf_", "mp_el_", "mp_hw_output_", "mp_dv_output_")) or
              "handoff_test" in name}
    if leaked:
        raise ValueError("private implementation exports leaked: " + ", ".join(sorted(leaked)))


def check_hw_output_exports(exports):
    names = {sym.split("@")[0] for sym in exports}
    actual = {name for name in names if name.startswith("mpv_host_hw_output_")}
    if actual != HW_OUTPUT_EXPORTS:
        raise ValueError("hardware output observation ABI missing or unexpected: " + repr(sorted(actual)))


def check_dv_output_exports(exports):
    actual = {sym.split("@")[0] for sym in exports if sym.startswith("mpv_host_dv_output_")}
    if actual != {DV_OUTPUT_EXPORT}:
        raise ValueError("DV output observation ABI missing or unexpected")


def check_dv_output_header(root, manifest):
    header = base.unique_path(root, DV_OUTPUT_HEADER).read_bytes()
    if header != (ROOT / "native/mpv/host_dv_output_api.h").read_bytes():
        raise ValueError("DV output observation installed header differs")
    blob = hashlib.sha1(b"blob " + str(len(header)).encode() + b"\0" + header).hexdigest()
    expected = {"abiVersion": 65536, "header": DV_OUTPUT_HEADER,
                "headerSHA256": hashlib.sha256(header).hexdigest(), "headerGitBlob": blob,
                "recordBytes": 56, "exports": [DV_OUTPUT_EXPORT], "targetRuntimeVerified": False}
    if manifest.get("dolbyVisionOutputObservation") != expected:
        raise ValueError("DV output observation ABI manifest mismatch")
    probe = r"""
#include <stddef.h>
#include "mpv/host_dv_output_api.h"
_Static_assert(MPV_HOST_DV_OUTPUT_ABI_VERSION == 0x10000u, "ABI");
_Static_assert(sizeof(mpv_host_dv_output_record)==56, "record");
_Static_assert(offsetof(mpv_host_dv_output_record,session_id)==8, "session");
_Static_assert(offsetof(mpv_host_dv_output_record,load_generation)==16, "load");
_Static_assert(offsetof(mpv_host_dv_output_record,surface_generation)==24, "surface");
_Static_assert(offsetof(mpv_host_dv_output_record,observation_epoch)==32, "epoch");
_Static_assert(offsetof(mpv_host_dv_output_record,submit_serial)==40, "serial");
_Static_assert(offsetof(mpv_host_dv_output_record,flags)==48, "flags");
_Static_assert(offsetof(mpv_host_dv_output_record,output_range)==52, "range");
_Static_assert(MPV_HOST_DV_RPU_APPLIED==1 && MPV_HOST_DV_EL_ATTACHED==2 &&
               MPV_HOST_DV_FEL_APPLIED==4 && MPV_HOST_DV_EL_RESIDUAL_INACTIVE==8, "flags");
_Static_assert(MPV_HOST_DV_RANGE_UNKNOWN==0 && MPV_HOST_DV_RANGE_SDR==1 &&
               MPV_HOST_DV_RANGE_HDR10==2 && MPV_HOST_DV_RANGE_HLG==3, "range");
typedef int (*snapshot_t)(struct mpv_handle*,mpv_host_dv_output_record*);
_Static_assert(_Generic(&mpv_host_dv_output_snapshot_v1, snapshot_t:1, default:0), "signature");
"""
    subprocess.run(["cc", "-std=c11", "-Werror", "-fsyntax-only", "-x", "c",
                    "-I" + str(root / "include"), "-"], input=probe,
                    text=True, check=True, timeout=30)


def check_hw_output_header(root, manifest):
    path = base.unique_path(root, HW_OUTPUT_HEADER)
    header = path.read_bytes()
    blob = hashlib.sha1(b"blob " + str(len(header)).encode() + b"\0" + header).hexdigest()
    if (header != (ROOT / "native/mpv/host_hw_output_api.h").read_bytes()
        or blob != HW_OUTPUT_HEADER_GIT_BLOB
        or hashlib.sha256(header).hexdigest() != HW_OUTPUT_HEADER_SHA256):
        raise ValueError("hardware output observation installed header differs")
    expected = {
        "abiVersion": 65536, "header": HW_OUTPUT_HEADER,
        "headerSHA256": HW_OUTPUT_HEADER_SHA256,
        "headerGitBlob": HW_OUTPUT_HEADER_GIT_BLOB, "recordBytes": 56,
        "exports": sorted(HW_OUTPUT_EXPORTS), "targetRuntimeVerified": False,
    }
    if manifest.get("hardwareOutputObservation") != expected:
        raise ValueError("hardware output observation ABI manifest mismatch")
    probe = r"""
#include <stddef.h>
#include "mpv/host_hw_output_api.h"
_Static_assert(MPV_HOST_HW_OUTPUT_ABI_VERSION == 0x10000u, "ABI");
_Static_assert(sizeof(mpv_host_hw_output_record)==56, "record size");
_Static_assert(offsetof(mpv_host_hw_output_record, session_id)==8, "session offset");
_Static_assert(offsetof(mpv_host_hw_output_record, load_generation)==16, "load offset");
_Static_assert(offsetof(mpv_host_hw_output_record, surface_generation)==24, "surface offset");
_Static_assert(offsetof(mpv_host_hw_output_record, observation_epoch)==32, "epoch offset");
_Static_assert(offsetof(mpv_host_hw_output_record, submit_serial)==40, "serial offset");
_Static_assert(offsetof(mpv_host_hw_output_record, state)==48, "state offset");
_Static_assert(MPV_HOST_HW_ATTACH==1 && MPV_HOST_HW_DETACH==2 && MPV_HOST_HW_LOAD==3
    && MPV_HOST_HW_SEEK==4 && MPV_HOST_HW_STOP==5 && MPV_HOST_HW_RESIZE==6
    && MPV_HOST_HW_CLOSE==7, "control enum");
_Static_assert(MPV_HOST_HW_UNKNOWN==0 && MPV_HOST_HW_PENDING==1 &&
    MPV_HOST_HW_HARDWARE==2 && MPV_HOST_HW_SOFTWARE==3, "state enum");
typedef int (*control_t)(struct mpv_handle*,uint32_t,uint64_t,uint64_t,uint64_t,uint64_t);
typedef int (*snapshot_t)(struct mpv_handle*,mpv_host_hw_output_record*);
_Static_assert(_Generic(&mpv_host_hw_output_control_v1, control_t:1, default:0), "control signature");
_Static_assert(_Generic(&mpv_host_hw_output_snapshot_v1, snapshot_t:1, default:0), "snapshot signature");
"""
    subprocess.run(["cc", "-std=c11", "-Werror", "-fsyntax-only", "-x", "c",
                    "-I" + str(root / "include"), "-"], input=probe,
                    text=True, check=True, timeout=30)


TELEMETRY_MARKERS = (b"DV_PAIR reason=", b"DV_RENDER reason=",
                     b"vidall-dovi-reshape", b"vidall-dovi-fel-nlq")

COOPERATIVE_CODEC_MARKERS = (b"ohcodec_async_receive\0", b"ohcodec_retry_pending\0",
                             b"OHCodec progress wait:", b"OHCodec progress flush:",
                             b"ohcodec_async_eof\0", b"ohcodec_perf_observation\0", b"OHCodec perf v1")
COOPERATIVE_MPV_MARKER = b"OHCodec asynchronous retry scheduler enabled"
COOPERATIVE_SCOPE_DISABLED_MARKER = b"OHCodec cooperative retry disabled (no confirmed P7 BL/EL pair)"
COOPERATIVE_MPV_MARKERS = (COOPERATIVE_MPV_MARKER, COOPERATIVE_SCOPE_DISABLED_MARKER,
                           b"OHCodec ordinary receive synchronous; cooperative EOF scheduler enabled",
                           b"vidall-perf-observation", b"VIDALL_PERF_V1 stage=decoder-avframe", b"VIDALL_PERF_V1 stage=decoder-delivery",
                           b"VIDALL_PERF_V1 stage=vo-drop-before-draw", b"VIDALL_PERF_V1 stage=gpu-valid-submit",
                           b"VIDALL_PERF_V2 stage=vo-draw-segments", b"VIDALL_PERF_V2 stage=lp-vulkan",
                           b"VIDALL_PERF_V2 stage=lp-cache", b"VIDALL_PERF_V2 stage=lp-gpu-samples",
                           b"VIDALL_PERF_V3 stage=software-el-upload",
                           b"scope=vo-lifetime", b"gpu_upload_completion=unavailable",
                           b"pool_released_handles=", b"pool_storage_estimate_bytes=",
                           b"packed_frames=", b"packed_source_chroma_planes=", b"packed_uploads=",
                           b"packed_preupload_fallbacks=", b"packed_upload_failures=", b"packed_copy_bytes=",
                           b"packed_filter_precision_fallbacks=", b"packed_layout_fallbacks=", b"packed_scratch_fallbacks=",
                           b"packed_copy_calls=", b"packed_copy_total_ns=", b"packed_copy_max_ns=")

def check_cooperative_markers(codec_data, mpv_data):
    # NUL-delimited AVOption names plus concrete progress and scheduler strings.
    # This is static binding evidence only, not proof of runtime negotiation.
    missing = [m.rstrip(b"\0").decode("ascii") for m in COOPERATIVE_CODEC_MARKERS
               if m not in codec_data]
    missing += [marker.decode("ascii") for marker in COOPERATIVE_MPV_MARKERS if marker not in mpv_data]
    if missing:
        raise ValueError("cooperative OHCodec markers missing from exact runtime: " + ", ".join(missing))

def check_telemetry_markers(data):
    # Source/binary presence only; not evidence that the device executed shaders.
    missing = [marker.decode("ascii") for marker in TELEMETRY_MARKERS if marker not in data]
    if missing:
        raise ValueError("DV observation markers missing from exact libmpv: " + ", ".join(missing))

# 新 producer 的 GnuTLS 专属、严格 peer leaf DER 能力；标记不是设备握手验收。
TLS_PEER_PIN = {
    "version": 1,
    "option": "vidall_peer_cert_sha256",
    "editFile": "tls-peer-pin-edits.json",
    "preFixGitBlobs": {
        "libavformat/tls_gnutls.c": "c40c2cd7f35704d9599ddbae122db0a088e3a3f5",
        "libavformat/http.c": "04ed992070456782dceaa01656cf650c8f1a6709",
        "libavformat/tls.c": "3eab305f568c7f503e99c1bdefa982d256d3a9b9"
    },
    "backend": "GnuTLS",
    "fingerprint": "leaf DER SHA-256 lowercase hex",
    "verification": "strict CA and hostname plus exact leaf; client HTTPS original URL; no redirects"
}
HTTPS_IGNORE_SCOPE = {
    "version": 1,
    "option": "vidall_https_ignore_origin",
    "editFile": "https-ignore-scope-edits.json",
    "backend": "GnuTLS",
    "policy": "explicit verification exception for original RFC1918 IPv4 HTTPS resource only; no proxy, redirects, reused URL/options or nested reference"
}
TLS_IGNORE_MARKERS = (b"vidall_https_ignore_origin\0", b"Invalid scoped HTTPS certificate exception",
                      b"Scoped HTTPS certificate exception cannot change resource or policy",
                      b"Scoped HTTPS certificate exception cannot reuse a different request",
                      b"Scoped HTTPS certificate exception requires HTTP client")
TLS_PIN_MARKERS = (b"vidall_peer_cert_sha256\0", b"Invalid pinned TLS client configuration",
                   b"Pinned TLS leaf fingerprint mismatch", b"Pinned TLS requires a supported HTTPS client",
                   b"Pinned TLS request cannot change URL or protocol",
                   b"Pinned TLS option must not originate in URI query")
TLS_PRIVATE_PREFIXES = ("vidall_parse_peer_pin", "vidall_verify_peer_pin", "vidall_peer_pin",
                        "reject_vidall_pin_query", "vidall_query_pin_present",
                        "vidall_ignore_", "vidall_lan_authority", "vidall_decimal")

def check_tls_peer_pin(manifest, config, data):
    if json.dumps(manifest.get("source", {}).get("tlsPeerPin"), sort_keys=True) != json.dumps(TLS_PEER_PIN, sort_keys=True):
        raise ValueError("exact GnuTLS leaf DER producer provenance differs")
    for name, value in (("GNUTLS", 1), ("OPENSSL", 0), ("MBEDTLS", 0), ("LIBTLS", 0)):
        if not re.search(r"^#define CONFIG_" + name + r" " + str(value) + r"\s*$", config, re.M):
            raise ValueError("unexpected TLS backend compile configuration: " + name)
    if any(marker not in data for marker in TLS_PIN_MARKERS):
        raise ValueError("compiled GnuTLS exact leaf DER capability markers missing")
    if json.dumps(manifest.get("source", {}).get("httpsIgnoreScope"), sort_keys=True) != json.dumps(HTTPS_IGNORE_SCOPE, sort_keys=True):
        raise ValueError("scoped HTTPS exception producer provenance differs")
    if any(marker not in data for marker in TLS_IGNORE_MARKERS):
        raise ValueError("compiled scoped HTTPS exception capability markers missing")

VERSIONED_AV = re.compile(r"@LIB(?:AV(?:CODEC|FORMAT|FILTER|UTIL)|SW(?:SCALE|RESAMPLE))_\d+")
PRIVATE_DEP = re.compile(r"^lib(?:smbclient|samba|krb5|talloc|tevent|gnutls|nettle|hogweed|gmp|tasn1|placebo|dovi|shaderc)")


def all_rows(root, entries):
    if not isinstance(entries, list) or not entries:
        raise ValueError("缺少完整文件清单")
    rows = {}
    for entry in entries:
        p = entry.get("path")
        path = base.unique_path(root, p)
        if p in rows or type(entry.get("size")) is not int or entry["size"] < 0 or (
                not isinstance(entry.get("sha256"), str) or not base.HEX64.fullmatch(entry["sha256"])):
            raise ValueError("文件清单记录无效")
        if path.stat().st_size != entry["size"] or base.digest(path) != entry["sha256"]:
            raise ValueError("新候选文件摘要不符: " + p)
        rows[p] = (entry["size"], entry["sha256"])
    return rows


def expected_source_patches(lock):
    # Verify the producer's complete, ordered source-patch closure against
    # bytes in this exact B checkout, not simply the manifest's commit name.
    order = ("mpv", "libplacebo", "mpvLifecycle", "mpvVulkanCompat",
             "mpvHostRecovery", "mpvDVObservation", "libplaceboDVObservation",
             "mpvOHCodecRetry", "mpvOHCodecP7Scope", "mpvOHCodecEofPerf",
             "libplaceboPerfSegments", "mpvPerfSegments", "mpvMELUnusedELUpload", "mpvFELUploadObservation", "mpvFELTextureReuse", "mpvHardwareOutputObservation", "mpvFELChromaInterleave", "mpvDVOutputObservation")
    rows = []
    for key in order:
        path = lock["initialPorts"][key]
        data = (ROOT / path).read_bytes()
        blob = hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()
        rows.append({"path": path, "gitBlob": blob, "size": len(data),
                     "target": "libplacebo" if key.startswith("libplacebo") else "mpv"})
    return rows

def metadata(root, manifest, lock, producer, patch_commit):
    if not base.HEX40.fullmatch(producer) or not base.HEX40.fullmatch(patch_commit):
        raise ValueError("需要固定的 producer/patch commit")
    source = manifest.get("source", {})
    status = ("formalArtifactAllowed", "targetRuntimeVerified", "diagnosticInjection",
              "historicalToolchainIdentityProven", "completeSupplyChainCertification")
    if (manifest.get("schemaVersion") != 1 or manifest.get("id") != lock["finalProducerPackageId"] or
        manifest.get("producer") != "ohos_ijkplayer" or manifest.get("producerCommit") != producer or
        manifest.get("targetAbi") != lock["targetAbi"] or
        any(manifest.get(flag) is not False for flag in status) or
        manifest.get("deviceAcceptanceStatus") != "pending" or
        source.get("ffmpegCommit") != lock["sources"]["ffmpeg"]["commit"] or
        source.get("version") != lock["sources"]["ffmpeg"]["version"] or
        source.get("mpvCommit") != lock["sources"]["mpv"]["commit"] or
        source.get("libplaceboCommit") != lock["sources"]["libplacebo"]["commit"] or
        source.get("patchCommit") != patch_commit):
        raise ValueError("新八库候选身份/状态/版本不符")
    rows = all_rows(root, manifest["files"])
    libs = all_rows(root, manifest["libraries"])
    expected = {f"lib/{name}.so.{major}" for name, major in lock["ffmpegCandidateLibraries"].items()}
    expected |= {"lib/libmpv.so", "lib/libc++_shared.so"}
    if set(libs) != expected or any(row[0] <= 0 or rows.get(p) != row for p, row in libs.items()):
        raise ValueError("八库 ABI 或完整清单绑定不符")
    actual = set()
    for p in root.rglob("*"):
        if p.is_symlink():
            raise ValueError("候选物理输入包含 symlink")
        if p.is_file():
            actual.add(p.relative_to(root).as_posix())
    if actual != set(rows) | {"manifest.json"}:
        raise ValueError("未列出或缺失的物理候选文件")
    actual_libraries = {"lib/" + p.name for p in (root / "lib").iterdir()
                        if p.is_file() and ".so" in p.name}
    if actual_libraries != expected:
        raise ValueError("候选目录有旧 ABI 或多余库")
    for lib, major in lock["ffmpegCandidateLibraries"].items():
        paths = [f"include/{lib}/version_major.h", f"include/{lib}/version.h"]
        macro = re.compile(r"^\s*#\s*define\s+" + lib.upper() + r"_VERSION_MAJOR\s+" +
                           re.escape(major) + r"(?:\s|$)", re.M)
        if not any(path in rows and macro.search(base.unique_path(root, path).read_text()) for path in paths):
            raise ValueError("header ABI mismatch: " + lib)
        pc = base.unique_path(root, f"lib/pkgconfig/{lib}.pc").read_text()
        if not re.search(r"^Version:\s*" + re.escape(major) + r"\.", pc, re.M):
            raise ValueError("pkg-config ABI mismatch: " + lib)
        if not re.search(r"(?:^|\s)-l:" + re.escape(f"{lib}.so.{major}") + r"(?:\s|$)", pc, re.M):
            raise ValueError("pkg-config does not link the exact SONAME: " + lib)
    configs = [name for name in rows if PurePosixPath(name).name == "config_components.h"]
    if len(configs) != 1 or not re.search(r"^#define CONFIG_DOVI_SPLIT_BSF 1\s*$",
            base.unique_path(root, configs[0]).read_text(), re.M):
        raise ValueError("missing dovi_split compile config")
    for name in ("include/mpv/client.h", "include/mpv/ohcodec_terminal.h",
                 RECOVERY_HEADER, HW_OUTPUT_HEADER, "include/libplacebo/vulkan.h", "include/libplacebo/opengl.h",
                 "evidence/COMBINED-ELF-REPORT.json", "evidence/combined-sources.lock.json",
                 "evidence/mpv-link.map"):
        if name not in rows:
            raise ValueError("new core evidence missing: " + name)
    header = base.unique_path(root, RECOVERY_HEADER).read_bytes()
    if header != (ROOT / "native/mpv/host_recovery_api.h").read_bytes():
        raise ValueError("preserve-host recovery public ABI header mismatch")
    recovery = manifest.get("hostRecovery")
    if (not isinstance(recovery, dict) or recovery.get("abiVersion") != RECOVERY_ABI or
        recovery.get("header") != RECOVERY_HEADER or recovery.get("targetRuntimeVerified") is not False or
        recovery.get("headerSHA256") != hashlib.sha256(header).hexdigest() or
        recovery.get("historicalPublicGitBlob") != HISTORICAL_PUBLIC_BLOB or
        recovery.get("historicalRequiredPublicCount") != HISTORICAL_PUBLIC_COUNT or
        sorted(recovery.get("exports", [])) != sorted(RECOVERY)):
        raise ValueError("candidate preserve-host recovery ABI declaration missing or invalid")
    check_hw_output_header(root, manifest)
    check_dv_output_header(root, manifest)
    binding = json.loads(base.unique_path(root, "evidence/combined-sources.lock.json").read_text())["source"]
    patch_repo = binding["patchRepo"]
    if (patch_repo["commit"] != patch_commit or
        patch_repo.get("url") != "https://github.com/yaoshining/VidAll_Player.git" or
        patch_repo.get("patches") != expected_source_patches(lock)):
        raise ValueError("embedded ordered source patch provenance mismatch")
    if binding["phase18"]["libdovi"]["observedCommit"] != lock["sources"]["libdovi"]["commit"]:
        raise ValueError("embedded libdovi source identity mismatch")
    return libs


# 明确允许本次真实 ARM64 SDK 已验证的目标系统库；新依赖须显式审查。
OHOS_SYSTEM_LIBRARIES = {
    "libc.so", "libEGL.so", "libdeviceinfo_ndk.z.so", "libnative_buffer.so",
    "libnative_image.so", "libnative_window.so", "libohaudio.so", "libvulkan.so",
    "libz.so", "libnative_media_acodec.so", "libnative_media_codecbase.so",
    "libnative_media_core.so", "libnative_media_vdec.so", "libnative_media_venc.so",
}


def check_dynamic_dependency_closure(deps, delivered, library):
    missing = set(deps) - set(delivered) - OHOS_SYSTEM_LIBRARIES
    if missing:
        raise ValueError("DT_NEEDED absent from delivery or OHOS system allowlist: " +
                         library + ": " + ", ".join(sorted(missing)))


def elf_and_symbols(root, libs, readelf, nm):
    allowed = {PurePosixPath(path).name for path in libs}
    reports, imports, exports = {}, {}, {}
    for rel in sorted(libs):
        name = PurePosixPath(rel).name
        path = base.unique_path(root, rel)
        header = subprocess.check_output([readelf, "-h", str(path)], text=True, timeout=20)
        dynamic = subprocess.check_output([readelf, "-d", str(path)], text=True, timeout=20)
        deps = base.check_elf_text(header, dynamic, name, allowed)
        check_dynamic_dependency_closure(deps, allowed, name)
        if not re.search(r"Type:\s*DYN", header) or not re.search(r"Data:.*little endian", header):
            raise ValueError("unexpected ELF type/byte order")
        if re.search(r"\((?:RPATH|RUNPATH)\)", dynamic) or any(PRIVATE_DEP.match(dep) for dep in deps):
            raise ValueError("private dynamic dependency or RPATH")
        def syms(mode):
            out = subprocess.check_output([nm, "-D", mode, "--format=posix", str(path)],
                                          text=True, timeout=30)
            return {line.split()[0].replace("@@", "@") for line in out.splitlines() if line.split()}
        exports[name] = syms("--defined-only")
        imported = syms("--undefined-only")
        check_private_perf_dynsym(imported | exports[name], name)
        if any(sym.split("@")[0].startswith(TLS_PRIVATE_PREFIXES) for sym in imported | exports[name]):
            raise ValueError("private TLS pin helper leaked: " + name)
        imports[name] = {sym for sym in imported if VERSIONED_AV.search(sym)}
        if any(re.search(r"(^|_)smbc_|libsmbclient", sym) for sym in imported | exports[name]):
            raise ValueError("Samba API unexpectedly present")
        reports[name] = sorted(deps)
    if not TERMINAL <= {sym.split("@")[0] for sym in exports["libmpv.so"]}:
        raise ValueError("normal OHCodec terminal export missing")
    check_public_exports(exports["libmpv.so"])
    check_hw_output_exports(exports["libmpv.so"])
    check_dv_output_exports(exports["libmpv.so"])
    mpv_data = base.unique_path(root, "lib/libmpv.so").read_bytes()
    codec_data = base.unique_path(root, "lib/libavcodec.so.63").read_bytes()
    check_telemetry_markers(mpv_data)
    check_cooperative_markers(codec_data, mpv_data)
    if "libavcodec.so.63" not in reports["libmpv.so"] or not any(
            sym.split("@")[0] == "av_ohcodec_release_buffer" for sym in imports["libmpv.so"]):
        raise ValueError("MPV did not link FFmpeg9/OHCodec ABI")
    for name in reports:
        available = set().union(*(exports.get(dep, set()) for dep in reports[name]))
        if imports[name] - available:
            raise ValueError("unresolved direct FFmpeg ABI symbol: " + name)
    return reports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", required=True, type=Path)
    parser.add_argument("--expected-manifest-sha256", required=True)
    parser.add_argument("--expected-producer-commit", required=True)
    parser.add_argument("--expected-patch-commit", required=True)
    parser.add_argument("--readelf", default="readelf")
    parser.add_argument("--nm", default="llvm-nm")
    a = parser.parse_args()
    root = a.sdk.resolve(strict=True)
    manifest_file = base.unique_path(root, "manifest.json")
    if not base.HEX64.fullmatch(a.expected_manifest_sha256) or base.digest(manifest_file) != a.expected_manifest_sha256:
        raise ValueError("manifest 未由审查方固定")
    manifest = json.loads(manifest_file.read_text())
    lock = json.loads(LOCK.read_text())
    libs = metadata(root, manifest, lock, a.expected_producer_commit,
                    a.expected_patch_commit)
    check_tls_peer_pin(manifest, base.unique_path(root, "evidence/config.h").read_text(),
                       base.unique_path(root, "lib/libavformat.so.63").read_bytes())
    deps = elf_and_symbols(root, libs, a.readelf, a.nm)
    patch_rows = expected_source_patches(lock)
    blob_by_path = {row["path"]: row["gitBlob"] for row in patch_rows}
    print(json.dumps({"combinedCandidateAbiVerified": True, "source": manifest["source"],
        "producerCommit": manifest["producerCommit"], "dependencies": deps,
        "sourcePatchInventoryVerified": True, "sourcePatchCount": len(patch_rows),
        "privatePerfDynsymAllEightVerified": True,
        "p7ScopeGitBlob": blob_by_path[lock["initialPorts"]["mpvOHCodecP7Scope"]],
        "eofPerfGitBlob": blob_by_path[lock["initialPorts"]["mpvOHCodecEofPerf"]],
        "libplaceboPerfSegmentsGitBlob": blob_by_path[lock["initialPorts"]["libplaceboPerfSegments"]],
        "mpvPerfSegmentsGitBlob": blob_by_path[lock["initialPorts"]["mpvPerfSegments"]],
        "mpvMELUnusedELUploadGitBlob": blob_by_path[lock["initialPorts"]["mpvMELUnusedELUpload"]],
        "mpvFELUploadObservationGitBlob": blob_by_path[lock["initialPorts"]["mpvFELUploadObservation"]],
        "mpvFELTextureReuseGitBlob": blob_by_path[lock["initialPorts"]["mpvFELTextureReuse"]],
        "mpvHardwareOutputObservationGitBlob": blob_by_path[lock["initialPorts"]["mpvHardwareOutputObservation"]],
        "tlsPeerPinStaticCapabilityVerified": True,
        "tlsPeerPin": manifest["source"]["tlsPeerPin"],
        "httpsIgnoreScopeStaticCapabilityVerified": True,
        "httpsIgnoreScope": manifest["source"]["httpsIgnoreScope"],
        "mpvFELChromaInterleaveGitBlob": blob_by_path[lock["initialPorts"]["mpvFELChromaInterleave"]],
        "mpvDVOutputObservationGitBlob": blob_by_path[lock["initialPorts"]["mpvDVOutputObservation"]],
        "hardwareOutputObservationAbiVerified": True,
        "dvOutputObservationAbiVerified": True,
        "dolbyVisionOutputObservation": manifest["dolbyVisionOutputObservation"],
        "hardwareOutputObservation": manifest["hardwareOutputObservation"],
        "telemetryMarkerPresenceVerified": [marker.decode("ascii") for marker in TELEMETRY_MARKERS],
        "cooperativeMarkerPresenceVerified": [marker.rstrip(b"\0").decode("ascii") for marker in COOPERATIVE_CODEC_MARKERS] + [marker.decode("ascii") for marker in COOPERATIVE_MPV_MARKERS],
        "devicePlaybackVerified": False, "formalArtifactAllowed": False}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
