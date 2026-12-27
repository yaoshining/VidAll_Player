#!/usr/bin/env python3
"""Generate independent short Profile 7 inputs, using a locked GPL tool out of tree.

This stage verifies raw HEVC input and decoded layer markers, not MP4 muxing,
rendered video, device playback or an artifact suitable for release.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "native/config/dolby-vision-p7-fixture.lock.json"


def fetch(url, path, expected_sha=None):
    req = urllib.request.Request(url, headers={"User-Agent": "VidAll-DV-fixture"})
    with urllib.request.urlopen(req, timeout=60) as response:
        data = response.read(40 * 1024 * 1024)
    if expected_sha and hashlib.sha256(data).hexdigest() != expected_sha:
        raise ValueError("下载文件 SHA256 不符")
    path.write_bytes(data)


def cmd(args, timeout=180):
    return subprocess.check_output([str(a) for a in args], text=True, timeout=timeout)


def decode_markers(path, width, height, frames, marker, expected):
    # Lossless authored marker: independently sample luma centers of each bit.
    start_x, start_y, pitch, patch_w, patch_h, high, low = marker
    observed = []
    command = ["ffmpeg", "-v", "error", "-threads", "2", "-i", str(path),
               "-frames:v", str(frames), "-pix_fmt", "yuv420p10le",
               "-f", "rawvideo", "pipe:1"]
    with subprocess.Popen(command, stdout=subprocess.PIPE) as process:
        frame_bytes = width * height * 3
        for index in range(frames):
            buf = process.stdout.read(frame_bytes)
            if len(buf) != frame_bytes:
                raise ValueError("decoded marker frame missing")
            value = 0
            for bit in range(6):
                x = start_x + bit * pitch + patch_w // 2
                y = start_y + patch_h // 2
                code = struct.unpack_from("<H", buf, 2 * (y * width + x))[0]
                if code not in (high, low):
                    raise ValueError("marker pixel code invalid")
                value |= (code == high) << bit
            observed.append(value)
        if process.stdout.read(1) or process.wait(timeout=30):
            raise ValueError("marker decode frame count mismatch")
    if observed != expected:
        raise ValueError(f"marker order mismatch: {observed}")
    return observed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    out = args.out.resolve()
    if out.exists():
        raise ValueError("output must be fresh")
    out.mkdir(parents=True)
    lock = json.loads(LOCK.read_text())
    generator = out / "external_generator.py"
    fetch(lock["generator"]["url"], generator)
    if cmd(["git", "hash-object", generator]).strip() != lock["generator"]["gitBlob"]:
        raise ValueError("独立 GPL generator Git blob 不符")
    spec = importlib.util.spec_from_file_location("external_generator", generator)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    rpu = out / "rpu.bin"
    fetch(lock["rpu"]["url"], rpu, lock["rpu"]["sha256"])
    if rpu.stat().st_size != lock["rpu"]["size"]:
        raise ValueError("RPU 向量长度不符")
    package = out / "dovi.tar.gz"
    fetch(lock["hostFixtureTool"]["url"], package, lock["hostFixtureTool"]["sha256"])
    binary = out / "dovi_tool"
    with tarfile.open(package, "r:gz") as archive:
        choices = [m for m in archive.getmembers()
                   if m.isfile() and Path(m.name).name == "dovi_tool"]
        if len(choices) != 1:
            raise ValueError("fixture CLI archive does not contain one executable")
        binary.write_bytes(archive.extractfile(choices[0]).read())
    binary.chmod(0o700)
    frames = lock["frames"]
    tools = {tool: cmd([tool, flag]).splitlines()[0] for tool, flag in
             (("ffmpeg", "-version"), ("ffprobe", "-version"))}
    tools["x265"] = cmd(["dpkg-query", "-W", "-f=${Version}", "x265"]).strip()
    tools["dovi_tool"] = cmd([binary, "--version"]).strip()
    evidence = {"fixtureInputOnly": True, "containerMuxVerified": False,
                "devicePlaybackVerified": False, "formalArtifactAllowed": False,
                "frames": frames, "tools": tools, "variants": {}}
    deliver = out / "evidence"
    deliver.mkdir()
    # The external module implements the authored pattern/HEVC encoder.
    # Our wrapper independently verifies the decoded frame-marker order.
    for kind in lock["variants"]:
        w = out / kind
        w.mkdir()
        bl, el = w / "bl.hevc", w / "el.hevc"
        module._encode_x265("x265", bl, w / "bl.log", width=module.BL_WIDTH,
            height=module.BL_HEIGHT, frames=frames, bframes=0, hdr10=True,
            frame_factory=lambda i: module.make_bl_frame(frame_index=i))
        module._encode_x265("x265", el, w / "el.log", width=module.EL_WIDTH,
            height=module.EL_HEIGHT, frames=frames, bframes=0, hdr10=False,
            frame_factory=lambda i: module.make_el_frame(
                residual=kind == "FEL" and i >= frames // 2,
                frame_index=i if kind == "FEL" else None))
        edits = w / "edit.json"
        edit = {"duplicate": [{"source": 0, "offset": 1, "length": frames-1}]}
        if kind == "MEL":
            edit["mode"] = 1
        edits.write_text(json.dumps(edit))
        repeated, injected = w / "repeat.bin", w / "injected.hevc"
        combined = deliver / ("synthetic-p7-" + kind.lower() + ".hevc")
        cmd([binary, "editor", "--input", rpu, "--json", edits, "--rpu-out", repeated])
        cmd([binary, "inject-rpu", "--input", el, "--rpu-in", repeated, "--output", injected])
        cmd([binary, "mux", "--bl", bl, "--el", injected, "--output", combined])
        counts = module.validate_rpu_access_units(combined.read_bytes(), frames)
        extracted, out_bl, out_el = w / "extracted.bin", w / "demux-bl.hevc", w / "demux-el.hevc"
        cmd([binary, "extract-rpu", "--input", combined, "--rpu-out", extracted])
        cmd([binary, "demux", "--input", combined, "--bl-out", out_bl, "--el-out", out_el])
        info = cmd([binary, "info", "--input", extracted, "--frame", "0"])
        metadata = json.loads(info[info.find("{"):])
        if metadata.get("dovi_profile") != 7 or metadata.get("el_type") != kind:
            raise ValueError("P7 profile or EL type mismatch")
        el_check = module._check_el("ffmpeg", out_el, module.EL_WIDTH,
            module.EL_HEIGHT, frames, w / "decode-el.log", kind)
        bl_marker = decode_markers(out_bl, module.BL_WIDTH, module.BL_HEIGHT, frames,
            (64, 64, 96, 48, 64, 768, 192), list(range(frames)))
        # FEL EL marker positions come from the immutable authored script.
        el_marker = None
        if kind == "FEL":
            el_marker = decode_markers(out_el, module.EL_WIDTH, module.EL_HEIGHT,
                frames, (module.EL_WIDTH // 4 + 16, module.EL_HEIGHT // 2 - 16, 40, 20, 32,
                         module.EL_RESIDUAL, module.EL_NEUTRAL),
                list(range(frames)))
        evidence["variants"][kind] = {"profile": 7, "enhancementLayerType": kind,
            "rpuCounts": counts, "elCodes": el_check, "blMarkers": bl_marker,
            "elMarkers": el_marker, "file": combined.name,
            "sha256": hashlib.sha256(combined.read_bytes()).hexdigest(),
            "bytes": combined.stat().st_size}
    (deliver / "report.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print(json.dumps(evidence, indent=2))


if __name__ == "__main__":
    main()
