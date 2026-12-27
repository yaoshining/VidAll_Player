#!/usr/bin/env python3
"""Mux verified authored P7 raw streams, then run locked upstream container checks."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import urllib.request

ROOT = Path(__file__).resolve().parents[2]


def run(*args):
    return subprocess.check_output([str(x) for x in args], text=True, timeout=120)


def only(path, name):
    matches = list(path.rglob(name))
    if len(matches) != 1 or not matches[0].is_file():
        raise ValueError("fixture path not unique: " + name)
    return matches[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--input", required=True, type=Path)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--ffprobe", required=True, type=Path)
    p.add_argument("--mp4box", required=True, type=Path)
    a = p.parse_args()
    lock = json.loads((ROOT / "native/config/dolby-vision-p7-fixture.lock.json").read_text())
    report = json.loads(only(a.input, "report.json").read_text())
    if report.get("frames") != lock["frames"] or not report.get("fixtureInputOnly"):
        raise ValueError("raw input report mismatch")
    a.out.mkdir(parents=True, exist_ok=False)
    generator = a.out.parent / "locked-external-generator.py"
    with urllib.request.urlopen(lock["generator"]["url"], timeout=30) as response:
        generator.write_bytes(response.read(1024 * 1024))
    if run("git", "hash-object", generator).strip() != lock["generator"]["gitBlob"]:
        raise ValueError("external generator source mismatch")
    spec = importlib.util.spec_from_file_location("external_generator", generator)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    mp4box_version = subprocess.run([str(a.mp4box), "-version"], capture_output=True,
                                  text=True, check=True, timeout=30)
    report["containerTools"] = {
        "mp4box": (mp4box_version.stdout + mp4box_version.stderr).splitlines()[:3],
        "ffprobe": run(a.ffprobe, "-version").splitlines()[0],
    }
    for kind in lock["variants"]:
        raw = report["variants"][kind]
        source = only(a.input, "synthetic-p7-" + kind.lower() + ".hevc")
        if hashlib.sha256(source.read_bytes()).hexdigest() != raw["sha256"]:
            raise ValueError("raw HEVC SHA256 mismatch")
        target = a.out / ("synthetic-p7-" + kind.lower() + ".mp4")
        credential = a.out.parent / "temporary-mp4box-creds.key"
        try:
            run(a.mp4box, "-cred=" + str(credential), "-add",
                f"{source}:fps={lock['rate']}:dvp=7", "-new", target)
        finally:
            credential.unlink(missing_ok=True)
        probe = json.loads(run(a.ffprobe, "-v", "error", "-select_streams", "v:0",
                       "-show_streams", "-show_data", "-of", "json", target))
        packet = json.loads(run(a.ffprobe, "-v", "error", "-select_streams", "v:0",
                       "-show_packets", "-show_data", "-show_entries",
                       "packet=pts,dts,duration,data", "-of", "json", target))
        check = module.validate_mp4_probe(probe, lock["frames"])
        check["packetTimestamps"] = module.validate_mp4_packets(packet, lock["frames"],
                                require_no_reordering=True)
        check["rpuPerPacket"] = module.validate_rpu_video_packets(probe, packet, lock["frames"])
        raw["container"] = {"name": target.name, "bytes": target.stat().st_size,
            "sha256": hashlib.sha256(target.read_bytes()).hexdigest(), "check": check}
    report["containerMuxVerified"] = True
    report["devicePlaybackVerified"] = False
    report["formalArtifactAllowed"] = False
    (a.out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
