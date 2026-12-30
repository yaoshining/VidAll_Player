#!/usr/bin/env python3
"""候选分离路径与固定 producer ZIP 门禁：测试夹具不是实际 HAR。"""
import importlib.util
import io
import hashlib
import json
import re
from pathlib import Path
import tarfile
import tempfile
import unittest
import zipfile

HERE = Path(__file__).resolve().parent
def module(name, path):
    spec = importlib.util.spec_from_file_location(name, HERE / path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m
P = module("prep_test", "prepare.py")
B = module("build_test", "build-har.py")
V = module("verify_hw_test", "../../../native/scripts/verify-dv-combined-sdk.py")


class CandidateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_hw_output_v1_header_and_exports(self):
        h = self.root / V.HW_OUTPUT_HEADER
        h.parent.mkdir(parents=True)
        h.write_bytes((B.ROOT / "native/mpv/host_hw_output_api.h").read_bytes())
        expected = {"abiVersion": 65536, "header": V.HW_OUTPUT_HEADER,
                    "headerSHA256": V.HW_OUTPUT_HEADER_SHA256,
                    "headerGitBlob": V.HW_OUTPUT_HEADER_GIT_BLOB, "recordBytes": 56,
                    "exports": sorted(V.HW_OUTPUT_EXPORTS), "targetRuntimeVerified": False}
        V.check_hw_output_header(self.root, {"hardwareOutputObservation": expected})
        V.check_hw_output_exports(V.HW_OUTPUT_EXPORTS)
        for exports in ({}, {"mpv_host_hw_output_control_v1"},
                        V.HW_OUTPUT_EXPORTS | {"mpv_host_hw_output_extra"}):
            with self.assertRaises(ValueError):
                V.check_hw_output_exports(exports)
        with self.assertRaises(ValueError):
            V.check_private_perf_dynsym({"mp_hw_output_commit"}, "fixture.so")
        with self.assertRaises(ValueError):
            V.check_hw_output_header(self.root, {"hardwareOutputObservation": dict(expected, recordBytes=48)})
        h.write_bytes(h.read_bytes() + b"\n")
        with self.assertRaises(ValueError):
            V.check_hw_output_header(self.root, {"hardwareOutputObservation": expected})

    def test_dv_output_v1_header_exports_and_isolation(self):
        h = self.root / V.DV_OUTPUT_HEADER
        h.parent.mkdir(parents=True)
        data = (B.ROOT / "native/mpv/host_dv_output_api.h").read_bytes()
        h.write_bytes(data)
        expected = {"abiVersion": 65536, "header": V.DV_OUTPUT_HEADER,
                    "headerSHA256": hashlib.sha256(data).hexdigest(),
                    "headerGitBlob": hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest(),
                    "recordBytes": 56, "exports": [V.DV_OUTPUT_EXPORT], "targetRuntimeVerified": False}
        V.check_dv_output_header(self.root, {"dolbyVisionOutputObservation": expected})
        V.check_dv_output_exports({V.DV_OUTPUT_EXPORT})
        for exports in ({}, {V.DV_OUTPUT_EXPORT, "mpv_host_dv_output_extra"}):
            with self.assertRaises(ValueError):
                V.check_dv_output_exports(exports)
        with self.assertRaises(ValueError):
            V.check_private_perf_dynsym({"mp_dv_output_commit"}, "fixture.so")
        with self.assertRaises(ValueError):
            V.check_dv_output_header(self.root, {"dolbyVisionOutputObservation": dict(expected, recordBytes=48)})
        h.write_bytes(data + b"\n")
        with self.assertRaises(ValueError):
            V.check_dv_output_header(self.root, {"dolbyVisionOutputObservation": expected})

    def test_unlisted_dynamic_dependency_rejected(self):
        header = "Class: ELF64\nMachine: AArch64"
        dynamic = "(SONAME) Library soname: [libmpv.so]\n(NEEDED) Shared library: [libavcodec.so.63]\n(NEEDED) Shared library: [libvulkan.so]"
        delivered = {"libmpv.so", "libavcodec.so.63"}
        deps = V.base.check_elf_text(header, dynamic, "libmpv.so", delivered)
        V.check_dynamic_dependency_closure(deps, delivered, "libmpv.so")
        unknown = dynamic + "\n(NEEDED) Shared library: [libvidall_missing.so]"
        deps = V.base.check_elf_text(header, unknown, "libmpv.so", delivered)
        with self.assertRaisesRegex(ValueError, "libvidall_missing.so"):
            V.check_dynamic_dependency_closure(deps, delivered, "libmpv.so")

    def test_cleanup_attempts_both_projects_on_consumer_failure(self):
        for failure in (False, True):
            report, calls = {}, []
            def consumer():
                calls.append("consumer")
                if failure:
                    raise RuntimeError("consumer stop failed")
                return "consumer stopped"
            def player():
                calls.append("player")
                return "player stopped"
            if failure:
                with self.assertRaisesRegex(RuntimeError, "consumer stop failed"):
                    B.cleanup_projects(report, consumer, player)
                self.assertNotIn("consumerCleanup", report)
            else:
                B.cleanup_projects(report, consumer, player)
                self.assertEqual(report["consumerCleanup"], "consumer stopped")
            self.assertEqual(calls, ["consumer", "player"])
            self.assertEqual(report["playerCleanup"], "player stopped")

    def fixture(self, bad=False):
        tar = self.root / "fixture.tgz"
        content = b'{"candidate": true}'
        lib = b"test-library"
        codec = b"test-codec-library"
        fmt = b"test-format-library"
        with tarfile.open(tar, "w:gz") as f:
            for name, data in (("./manifest.json", content), ("./lib/libmpv.so", lib), ("./lib/libavcodec.so.63", codec), ("./lib/libavformat.so.63", fmt)):
                info = tarfile.TarInfo("../escape" if bad and "libmpv" in name else name)
                info.size = len(data)
                f.addfile(info, io.BytesIO(data))
        manifest = self.root / "manifest.json"
        manifest.write_bytes(content)
        library = self.root / "libmpv.so"
        library.write_bytes(lib)
        codec_library = self.root / "libavcodec.so.63"
        codec_library.write_bytes(codec)
        format_library = self.root / "libavformat.so.63"
        format_library.write_bytes(fmt)
        archive = self.root / "artifact.zip"
        with zipfile.ZipFile(archive, "w") as z:
            z.write(tar, "004-normal-core-ffmpeg9-dovi-candidate.tar.gz")
            z.write(manifest, "dv-combined/combined/manifest.json")
        lock = {"zipBytes": archive.stat().st_size, "zipSHA256": P.digest(archive),
                "tarSHA256": P.digest(tar), "manifestSHA256": P.digest(manifest),
                "libmpvSHA256": P.digest(library), "libmpvBytes": len(lib),
                "libavcodecSHA256": P.digest(codec_library), "libavcodecBytes": len(codec),
                "libavformatSHA256": P.digest(format_library), "libavformatBytes": len(fmt)}
        return archive, lock

    def test_fixed_zip_and_tar(self):
        archive, lock = self.fixture()
        self.assertTrue(P.unpack(archive, self.root / "verified", lock).is_dir())

    def test_wrong_cooperative_codec_hash(self):
        archive, lock = self.fixture()
        lock["libavcodecSHA256"] = "0" * 64
        with self.assertRaises(ValueError):
            P.unpack(archive, self.root / "verified", lock)

    def test_wrong_tls_format_hash(self):
        archive, lock = self.fixture()
        lock["libavformatSHA256"] = "0" * 64
        with self.assertRaises(ValueError):
            P.unpack(archive, self.root / "verified", lock)

    def test_tls_peer_pin_static_capability(self):
        import copy
        m = {"source": {"tlsPeerPin": copy.deepcopy(V.TLS_PEER_PIN),
                        "httpsIgnoreScope": copy.deepcopy(V.HTTPS_IGNORE_SCOPE)}}
        cfg = "#define CONFIG_GNUTLS 1\n#define CONFIG_OPENSSL 0\n#define CONFIG_MBEDTLS 0\n#define CONFIG_LIBTLS 0\n"
        data = b"\0".join(V.TLS_PIN_MARKERS + V.TLS_IGNORE_MARKERS)
        V.check_tls_peer_pin(m, cfg, data)
        for marker in V.TLS_PIN_MARKERS + V.TLS_IGNORE_MARKERS:
            with self.assertRaises(ValueError):
                V.check_tls_peer_pin(m, cfg, data.replace(marker, b""))
        with self.assertRaises(ValueError):
            V.check_tls_peer_pin(m, cfg.replace("GNUTLS 1", "GNUTLS 0"), data)
        absent = copy.deepcopy(m)
        del absent["source"]["httpsIgnoreScope"]
        with self.assertRaises(ValueError):
            V.check_tls_peer_pin(absent, cfg, data)
        for version in (True, 2):
            wrong = copy.deepcopy(m)
            wrong["source"]["httpsIgnoreScope"]["version"] = version
            with self.assertRaises(ValueError):
                V.check_tls_peer_pin(wrong, cfg, data)
        for version in (True, 2):
            m["source"]["tlsPeerPin"]["version"] = version
            with self.assertRaises(ValueError):
                V.check_tls_peer_pin(m, cfg, data)

    def test_wrong_zip_hash(self):
        archive, lock = self.fixture()
        lock["zipSHA256"] = "0" * 64
        with self.assertRaises(ValueError):
            P.unpack(archive, self.root / "verified", lock)

    def test_tar_traversal_rejected(self):
        archive, lock = self.fixture(bad=True)
        with self.assertRaises(ValueError):
            P.unpack(archive, self.root / "verified", lock)

    def test_precise_overlay(self):
        project, sdk = self.root / "project", self.root / "sdk"
        for rel in ("packages/vidall-player/src/main/cpp/CMakeLists.txt",
                    "packages/vidall-player/build-profile.json5", "native/cmake/fixed-cxx-runtime.cmake"):
            path = project / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((B.ROOT / rel).read_bytes())
        stable = project / B.STABLE
        stable.mkdir(parents=True)
        (stable / "sentinel").write_text("stable fixture")
        (sdk / "include").mkdir(parents=True)
        (sdk / "lib").mkdir()
        names = {"lib" + x for x in B.OLD_ABI.values()} | {"libmpv.so", "libc++_shared.so"}
        libs = []
        for name in names:
            path = sdk / "lib" / name
            path.write_text(name)
            libs.append({"path": "lib/" + name, "sha256": P.digest(path)})
        base, hashes, transforms = B.overlay(project, sdk, {"libraries": libs})
        self.assertEqual(set(hashes), names)
        self.assertEqual(len(transforms), 3)
        self.assertFalse(stable.exists())
        self.assertTrue((B.ROOT / B.STABLE).is_dir())
        self.assertEqual({p.name for p in (base / "arm64-v8a").iterdir()}, names)
        for rel in ("packages/vidall-player/src/main/cpp/CMakeLists.txt",
                    "packages/vidall-player/build-profile.json5"):
            self.assertNotIn("avcodec.so.62", (project / rel).read_text())

    def test_compile_include_canonical_token_paths(self):
        project = self.root / "project"
        base = project / B.CANDIDATE
        cwd = project / "packages/vidall-player/.cxx"
        cwd.mkdir(parents=True)
        cc = cwd / "compile_commands.json"
        rows = []
        for name in ("packages/vidall-player/src/main/cpp/napi_init.cpp",
                     "native/smb/mpv_smb_stream.cpp"):
            rows.append({"directory": str(cwd), "file": str(project / name),
                         "arguments": ["clang", "-I", "../../../" + B.CANDIDATE + "/include", "-c"]})
        cc.write_text(json.dumps(rows))
        self.assertTrue(B.compile_header_bindings(project, base, cc)["passed"])
        rows[0]["arguments"][2] = "../../../" + B.STABLE + "/include"
        cc.write_text(json.dumps(rows))
        with self.assertRaisesRegex(ValueError, "old stable headers"):
            B.compile_header_bindings(project, base, cc)

    def test_compile_include_missing_rejected(self):
        project = self.root / "project"
        project.mkdir()
        cc = project / "cc.json"
        cc.write_text(json.dumps([{"directory": str(project),
             "file": str(project / "native/smb/mpv_smb_stream.cpp"),
             "arguments": ["clang", "-I", "/not/candidate"]}]))
        with self.assertRaisesRegex(ValueError, "lacks pinned header root"):
            B.compile_header_bindings(project, project / B.CANDIDATE, cc)

    def test_official_strip_false_preserves_packaging(self):
        profile = self.root / "build-profile.json5"
        profile.write_text(json.dumps({"buildOption": {"nativeLib": {"librariesInfo": [
            {"name": "libbridge.so", "linkLibraries": ["libmpv.so"]}]}},
            "targets": [{"name": "deveco26", "config": {"buildOption": {"nativeLib": {"debugSymbol": {"strip": True, "exclude": ["x"]}}}}}]}))
        result = B.preserve_native_bytes(profile, {"libmpv.so", "libavcodec.so.63"})
        native = json.loads(profile.read_text())["buildOption"]["nativeLib"]
        self.assertFalse(native["debugSymbol"]["strip"])
        self.assertNotIn("exclude", native["debugSymbol"])
        self.assertEqual(native["librariesInfo"][0]["linkLibraries"], ["libmpv.so"])
        self.assertNotIn("filter", native)
        target = json.loads(profile.read_text())["targets"][0]["config"]["buildOption"]["nativeLib"]["debugSymbol"]
        self.assertEqual(target, {"strip": False})
        self.assertNotEqual(result["beforeSHA256"], result["afterSHA256"])


if __name__ == "__main__":
    unittest.main()
