#!/usr/bin/env python3
"""新 FFmpeg SDK 独立消费预检；绝不更新旧 004 producer 锁或授予发布许可。"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "native/config/dolby-vision-next.lock.json"
HEX40 = re.compile(r"[0-9a-f]{40}")
HEX64 = re.compile(r"[0-9a-f]{64}")


def unique_path(root, relative):
    if not isinstance(relative, str) or not relative or "\\" in relative:
        raise ValueError("无效 producer 路径")
    rel = PurePosixPath(relative)
    if rel.is_absolute() or ".." in rel.parts or str(rel) != relative or not rel.parts:
        raise ValueError("producer 路径越界或非规范")
    current = root
    for part in rel.parts:
        current = current / part
        if current.is_symlink():
            raise ValueError("producer 输入存在符号链接")
    if not current.is_file():
        raise ValueError("producer 文件缺失")
    return current


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def file_rows(root, rows):
    if not isinstance(rows, list) or not rows:
        raise ValueError("缺少完整 producer 文件清单")
    out = {}
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError("producer 文件记录错误")
        rel, size, sha = row.get("path"), row.get("size"), row.get("sha256")
        path = unique_path(root, rel)
        if rel in out or type(size) is not int or size <= 0 or not isinstance(sha, str) or not HEX64.fullmatch(sha):
            raise ValueError("producer 文件重复或摘要无效")
        if path.stat().st_size != size or digest(path) != sha:
            raise ValueError("producer 文件大小或 SHA-256 不匹配")
        out[rel] = (size, sha)
    return out


def verify_metadata(root, manifest, lock, expected_producer_commit):
    if not isinstance(manifest, dict) or not isinstance(expected_producer_commit, str) or not HEX40.fullmatch(expected_producer_commit):
        raise ValueError("必须提供经审查的 producer commit 和完整 manifest")
    source = manifest.get("source")
    if (manifest.get("schemaVersion") != 1 or manifest.get("id") != lock["candidateProducerId"] or
        manifest.get("producer") != "ohos_ijkplayer" or manifest.get("targetAbi") != lock["targetAbi"] or
        manifest.get("formalArtifactAllowed") is not False or manifest.get("diagnosticInjection") is not False or
        not isinstance(manifest.get("producerCommit"), str) or not HEX40.fullmatch(manifest["producerCommit"]) or manifest["producerCommit"] != expected_producer_commit or
        not isinstance(source, dict) or source.get("ffmpegCommit") != lock["sources"]["ffmpeg"]["commit"] or
        source.get("version") != lock["sources"]["ffmpeg"]["version"]):
        raise ValueError("候选 producer 身份、版本、目标或正式制品标记不符")
    files = file_rows(root, manifest.get("files"))
    libraries = file_rows(root, manifest.get("libraries"))
    majors = lock["ffmpegCandidateLibraries"]
    expected = {f"lib/{lib}.so.{major}" for lib, major in majors.items()}
    if set(libraries) != expected or not all(files.get(name) == row for name, row in libraries.items()):
        raise ValueError("六库 ABI 清单不匹配或不受完整清单绑定")
    actual_ffmpeg_libraries = {rel for rel in files if re.fullmatch(r"lib/lib(?:avcodec|avformat|avfilter|avutil|swscale|swresample)\.so(?:\..*)?", rel)}
    if actual_ffmpeg_libraries != expected:
        raise ValueError("发现旧 ABI 或意外 FFmpeg 库")
    physical = {f"lib/{path.name}" for path in (root / "lib").iterdir()
        if re.fullmatch(r"lib/lib(?:avcodec|avformat|avfilter|avutil|swscale|swresample)\\.so(?:\\..*)?", f"lib/{path.name}")}
    if physical != expected:
        raise ValueError("SDK 目录实际存在未锁定 FFmpeg 库")
    for lib, major in majors.items():
        candidates = [f"include/{lib}/version_major.h", f"include/{lib}/version.h"]
        macro = re.compile(r"^\s*#\s*define\s+" + lib.upper() + r"_VERSION_MAJOR\s+" + re.escape(major) + r"(?:\s|$)", re.M)
        if not any(path in files and macro.search(unique_path(root, path).read_text(encoding="utf-8")) for path in candidates):
            raise ValueError(f"头文件主版本不匹配：{lib}")
        pc = f"lib/pkgconfig/{lib}.pc"
        if pc not in files:
            raise ValueError(f"缺少 pkg-config：{lib}")
        version = re.search(r"^Version:\s*(\d+)\.", unique_path(root, pc).read_text(encoding="utf-8"), re.M)
        if not version or version.group(1) != major:
            raise ValueError(f"pkg-config 主版本不匹配：{lib}")
    configs = [rel for rel in files if PurePosixPath(rel).name == "config_components.h"]
    if len(configs) != 1 or not re.search(r"^#define CONFIG_DOVI_SPLIT_BSF 1\s*$", unique_path(root, configs[0]).read_text(encoding="utf-8"), re.M):
        raise ValueError("候选未提供 dovi_split 编译证据")
    return libraries


def check_elf_text(header, dynamic, expected_soname, allowed_ffmpeg):
    if not re.search(r"Class:\s*ELF64\b", header) or not re.search(r"Machine:\s*AArch64\b", header):
        raise ValueError("非 ARM64 ELF64")
    sonames = re.findall(r"\(SONAME\).*?\[([^\]]+)\]", dynamic)
    if sonames != [expected_soname]:
        raise ValueError("DT_SONAME 不符")
    needed = re.findall(r"\(NEEDED\).*?\[([^\]]+)\]", dynamic)
    for item in needed:
        if item.startswith("libsmbclient") or (re.match(r"lib(?:avcodec|avformat|avutil|avfilter|swscale|swresample)\.so", item) and item not in allowed_ffmpeg):
            raise ValueError("发现 Samba 或旧 FFmpeg 运行时依赖")
    return needed


def verify(root, manifest, lock, expected_producer_commit, reader="readelf"):
    root = root.resolve(strict=True)
    libraries = verify_metadata(root, manifest, lock, expected_producer_commit)
    allowed = {PurePosixPath(path).name for path in libraries}
    dependencies = {}
    for path in sorted(libraries):
        lib = unique_path(root, path)
        header = subprocess.check_output([reader, "-h", str(lib)], text=True, timeout=20, env={**os.environ, "LC_ALL": "C"})
        dynamic = subprocess.check_output([reader, "-d", str(lib)], text=True, timeout=20)
        name = PurePosixPath(path).name
        dependencies[name] = check_elf_text(header, dynamic, name, allowed)
    return {
        "candidateAbiPreflightPassed": True,
        "producerCommit": manifest["producerCommit"],
        "ffmpegCommit": manifest["source"]["ffmpegCommit"],
        "dependencies": dependencies,
        "doviSplitCompileConfigPresent": True,
        # target runtime BSF、完整八库、mpv FEL、设备实际输出以及许可仍独立验收。
        "runtimeBsfVerified": False,
        "mpvRebuilt": False,
        "devicePlaybackVerified": False,
        "formalArtifactAllowed": False
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--expected-producer-commit", required=True)
    parser.add_argument("--readelf", default="readelf")
    args = parser.parse_args()
    try:
        manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
        result = verify(args.sdk, manifest, json.loads(LOCK.read_text(encoding="utf-8")), args.expected_producer_commit, args.readelf)
    except (ValueError, OSError, subprocess.SubprocessError, KeyError) as exc:
        print(json.dumps({"candidateAbiPreflightPassed": False, "reason": str(exc), "formalArtifactAllowed": False}, ensure_ascii=False))
        return 1
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
