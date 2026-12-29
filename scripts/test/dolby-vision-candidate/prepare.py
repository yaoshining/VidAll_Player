#!/usr/bin/env python3
"""固定 A artifact 的原始 ZIP、tar、manifest 与 8 ELF，不改旧 004。"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import stat
import subprocess
import sys
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[3]
LOCK = ROOT / "native/config/dolby-vision-candidate-delivery.lock.json"


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for b in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(b)
    return h.hexdigest()


def path_parts(name):
    p = PurePosixPath(name)
    if p.is_absolute() or ".." in p.parts or "\\" in name:
        raise ValueError("artifact path escapes root")
    return p.parts


def unpack(zip_path, out, lock):
    if zip_path.stat().st_size != lock["zipBytes"] or digest(zip_path) != lock["zipSHA256"]:
        raise ValueError("producer artifact ZIP size/SHA differs")
    out.mkdir(parents=True, exist_ok=False)
    archive = out / "producer.tar.gz"
    external_manifest = out / "producer-manifest.json"
    with zipfile.ZipFile(zip_path) as z:
        items = [x for x in z.infolist() if not x.is_dir()]
        if len(items) != 2 or len({x.filename for x in items}) != 2:
            raise ValueError("producer ZIP unexpected file set")
        selected = {}
        for item in items:
            parts = path_parts(item.filename)
            if not parts or stat.S_IFMT(item.external_attr >> 16) == stat.S_IFLNK:
                raise ValueError("producer ZIP symlink")
            selected[parts[-1]] = item
        if set(selected) != {"004-normal-core-ffmpeg9-dovi-candidate.tar.gz", "manifest.json"}:
            raise ValueError("producer ZIP unexpected entries")
        for name, dest in (("004-normal-core-ffmpeg9-dovi-candidate.tar.gz", archive),
                           ("manifest.json", external_manifest)):
            with z.open(selected[name]) as source, dest.open("xb") as target:
                shutil.copyfileobj(source, target)
    if digest(archive) != lock["tarSHA256"] or digest(external_manifest) != lock["manifestSHA256"]:
        raise ValueError("producer tar or external manifest SHA differs")
    sdk = out / "sdk"
    sdk.mkdir()
    seen = set()
    total = 0
    with tarfile.open(archive, "r:gz") as tf:
        for member in tf:
            parts = path_parts(member.name)
            if not parts:
                if not member.isdir():
                    raise ValueError("unexpected root archive member")
                continue
            if parts in seen:
                raise ValueError("duplicate tar member")
            seen.add(parts)
            dest = sdk.joinpath(*parts)
            if member.isdir():
                dest.mkdir(parents=True, exist_ok=True)
                continue
            if not member.isfile():
                raise ValueError("tar links or special members rejected")
            total += member.size
            if total > 500 * 1024 * 1024:
                raise ValueError("producer tar expansion exceeds candidate limit")
            dest.parent.mkdir(parents=True, exist_ok=True)
            with tf.extractfile(member) as source, dest.open("xb") as target:
                shutil.copyfileobj(source, target)
    if digest(sdk / "manifest.json") != lock["manifestSHA256"] or (
            sdk / "manifest.json").read_bytes() != external_manifest.read_bytes():
        raise ValueError("internal/external manifest mismatch")
    for name, key in (("libmpv.so", "libmpv"), ("libavcodec.so.63", "libavcodec"),
                      ("libavformat.so.63", "libavformat")):
        lib = sdk / "lib" / name
        if lib.stat().st_size != lock[key + "Bytes"] or digest(lib) != lock[key + "SHA256"]:
            raise ValueError("actual cooperative core size/SHA differs: " + name)
    return sdk


def verify(sdk, lock, readelf, nm):
    proc = subprocess.run([sys.executable, "-B",
        str(ROOT / "native/scripts/verify-dv-combined-sdk.py"), "--sdk", str(sdk),
        "--expected-manifest-sha256", lock["manifestSHA256"],
        "--expected-producer-commit", lock["producerCommit"],
        "--expected-patch-commit", lock["patchCommit"], "--readelf", readelf,
        "--nm", nm], check=False, text=True, capture_output=True, timeout=600)
    if proc.returncode:
        print(proc.stderr, file=sys.stderr)
        raise ValueError("candidate ELF consumer verification failed")
    result = json.loads(proc.stdout)
    if result.get("combinedCandidateAbiVerified") is not True or result.get("formalArtifactAllowed") is not False or result.get("tlsPeerPinStaticCapabilityVerified") is not True or result.get("dvOutputObservationAbiVerified") is not True:
        raise ValueError("candidate verifier refused")
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--zip", type=Path, required=True)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--readelf", default="readelf")
    p.add_argument("--nm", default="llvm-nm")
    a = p.parse_args()
    lock = json.loads(LOCK.read_text())
    sdk = unpack(a.zip.resolve(strict=True), a.out.resolve(), lock)
    report = verify(sdk, lock, a.readelf, a.nm)
    report["delivery"] = lock
    report["targetRuntimeVerified"] = False
    (a.out / "candidate-abi-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
