#!/usr/bin/env python3
"""检查候选初始 OHOS 补丁能否应用到指定上游源码。绝不编译、安装或声明正式支持。"""
import argparse
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "native/config/dolby-vision-next.lock.json"


def run(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args], text=True, timeout=90).strip()


def verify_checkout(root, commit):
    if run(root, "rev-parse", "HEAD") != commit:
        raise ValueError("实际源码提交不符")
    if run(root, "status", "--porcelain"):
        raise ValueError("预检要求清洁的锁定源码")


def main():
    opts = argparse.ArgumentParser(description=__doc__)
    opts.add_argument("--mpv", type=Path, required=True)
    opts.add_argument("--libplacebo", type=Path, required=True)
    opts.add_argument("--ohos-builder", type=Path, required=True)
    args = opts.parse_args()
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    sources = lock["sources"]
    patches = lock["initialPorts"]
    for root, key in ((args.mpv, "mpv"), (args.libplacebo, "libplacebo"), (args.ohos_builder, "ohosLibplaceboPatch")):
        verify_checkout(root, sources[key]["commit"])
    builder = sources["ohosLibplaceboPatch"]
    blob = run(args.ohos_builder, "rev-parse", "HEAD:" + builder["path"])
    libpl_patch = ROOT / patches["libplacebo"]
    if blob != builder["gitBlob"] or libpl_patch.read_bytes() != (args.ohos_builder / builder["path"]).read_bytes():
        raise ValueError("libplacebo 初始补丁与锁定原始内容不符")
    # only source applicability: no checkout or staged bytes are modified.
    for root, path, commit in ((args.mpv, ROOT / patches["mpv"], sources["mpv"]["commit"]),
                                (args.libplacebo, libpl_patch, sources["libplacebo"]["commit"])):
        subprocess.run(["git", "-C", str(root), "apply", "--check", str(path)], check=True, timeout=90)
        verify_checkout(root, commit)
    print(json.dumps({"sourcePatchApplyCheckPassed": True, "mpv": sources["mpv"]["commit"],
        "libplacebo": sources["libplacebo"]["commit"], "ohosLibplaceboPatch": builder["gitBlob"],
        "targetCompileVerified": False, "phase28To31PortVerified": False,
        "devicePlaybackVerified": False, "formalArtifactAllowed": False}, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
