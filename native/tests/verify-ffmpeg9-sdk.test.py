#!/usr/bin/env python3
"""合约夹具验证，绝不将模拟二进制当作目标 SDK。"""
import copy
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("verifyffmpeg9", HERE.parent / "scripts/verify-ffmpeg9-sdk.py")
V = importlib.util.module_from_spec(spec)
spec.loader.exec_module(V)
LOCK = json.loads(V.LOCK.read_text(encoding="utf-8"))


class CandidateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.rows = []
        libs = []
        for lib, major in LOCK["ffmpegCandidateLibraries"].items():
            libs.append(self.add(f"lib/{lib}.so.{major}", b"synthetic, not an ELF"))
            self.add(f"include/{lib}/version_major.h", f"#define {lib.upper()}_VERSION_MAJOR  {major}\n".encode())
            self.add(f"lib/pkgconfig/{lib}.pc", f"Version: {major}.0.0\n".encode())
        self.add("evidence/config_components.h", b"#define CONFIG_DOVI_SPLIT_BSF 1\n")
        self.manifest = {
            "schemaVersion": 1,
            "id": LOCK["candidateProducerId"],
            "producer": "ohos_ijkplayer",
            "producerCommit": "a" * 40,
            "source": {"ffmpegCommit": LOCK["sources"]["ffmpeg"]["commit"], "version": "9.1"},
            "targetAbi": "arm64-v8a",
            "formalArtifactAllowed": False,
            "diagnosticInjection": False,
            "files": self.rows,
            "libraries": libs
        }

    def tearDown(self):
        self.temp.cleanup()

    def add(self, rel, data):
        dst = self.root / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
        row = {"path": rel, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        self.rows.append(row)
        return row

    def verify(self, manifest=None):
        return V.verify_metadata(self.root, self.manifest if manifest is None else manifest, LOCK, "a" * 40)

    def test_valid_metadata_only(self):
        self.assertEqual(len(self.verify()), 6)
        # 合成字节会被真实 readelf 门禁拒绝（不依赖某个主机 readelf 路径）。
        with self.assertRaises((ValueError, OSError, V.subprocess.SubprocessError)):
            V.verify(self.root, self.manifest, LOCK, "a" * 40, reader="readelf")

    def test_wrong_identity(self):
        for path, value in (("id", "old-core"), ("producerCommit", "master"), ("targetAbi", "x86_64"),
                            ("formalArtifactAllowed", True), ("diagnosticInjection", True)):
            m = copy.deepcopy(self.manifest)
            m[path] = value
            with self.assertRaises(ValueError):
                self.verify(m)
        m = copy.deepcopy(self.manifest)
        m["source"]["version"] = "8.0"
        with self.assertRaises(ValueError):
            self.verify(m)

    def test_mismatched_soname_and_omitted_library(self):
        m = copy.deepcopy(self.manifest)
        m["libraries"] = m["libraries"][1:]
        with self.assertRaisesRegex(ValueError, "六库"):
            self.verify(m)
        # 额外旧库即使未列入 manifest 也必须失败。
        (self.root / "lib/libavcodec.so.62").write_bytes(b"old")
        with self.assertRaisesRegex(ValueError, "实际存在"):
            self.verify()

    def test_duplicate_and_digest(self):
        m = copy.deepcopy(self.manifest)
        m["files"].append(m["files"][0])
        with self.assertRaisesRegex(ValueError, "重复"):
            self.verify(m)
        path = self.root / self.manifest["files"][0]["path"]
        path.write_bytes(b"wrong")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            self.verify()

    def test_path_escape_and_symlink(self):
        m = copy.deepcopy(self.manifest)
        m["files"][0]["path"] = "lib/../../outside"
        with self.assertRaisesRegex(ValueError, "越界"):
            self.verify(m)
        path = self.root / self.manifest["files"][0]["path"]
        path.unlink()
        path.symlink_to(self.root / "lib/libavformat.so.63")
        with self.assertRaisesRegex(ValueError, "符号链接"):
            self.verify()

    def test_missing_dovi_split_and_old_header(self):
        path = self.root / "evidence/config_components.h"
        data = b"#define CONFIG_DOVI_SPLIT_BSF 0\n"
        path.write_bytes(data)
        for row in self.rows:
            if row["path"] == "evidence/config_components.h":
                row.update(size=len(data), sha256=hashlib.sha256(data).hexdigest())
        with self.assertRaisesRegex(ValueError, "dovi_split"):
            self.verify()
        # 单独修改真实 header 并更新其摘要，仍必须按内容拒绝。
        data = b"#define LIBAVCODEC_VERSION_MAJOR 62\n"
        rel = "include/libavcodec/version_major.h"
        (self.root / rel).write_bytes(data)
        for row in self.rows:
            if row["path"] == rel:
                row.update(size=len(data), sha256=hashlib.sha256(data).hexdigest())
        with self.assertRaisesRegex(ValueError, "头文件主版本"):
            self.verify()

    def test_elf_parse(self):
        header = "Class:                             ELF64\nMachine:                           AArch64\n"
        dynamic = " 0x... (SONAME) Library soname: [libavcodec.so.63]\n 0x... (NEEDED) Shared library: [libavutil.so.61]\n"
        allowed = {"libavcodec.so.63", "libavutil.so.61"}
        self.assertEqual(V.check_elf_text(header, dynamic, "libavcodec.so.63", allowed), ["libavutil.so.61"])
        for value in (dynamic.replace("libavutil.so.61", "libavutil.so.60"),
                      dynamic.replace("libavutil.so.61", "libsmbclient.so.0"),
                      dynamic.replace("libavcodec.so.63", "libavcodec.so.62")):
            with self.assertRaises(ValueError):
                V.check_elf_text(header, value, "libavcodec.so.63", allowed)
        with self.assertRaisesRegex(ValueError, "ARM64"):
            V.check_elf_text(header.replace("AArch64", "X86-64"), dynamic, "libavcodec.so.63", allowed)


if __name__ == "__main__":
    unittest.main()
