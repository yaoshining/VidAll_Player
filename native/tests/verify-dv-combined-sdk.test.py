#!/usr/bin/env python3
"""Combined metadata negative controls; actual ELF/target independent verification follows."""
import copy
import importlib.util
import json
import hashlib
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("combined_sdk", ROOT / "native/scripts/verify-dv-combined-sdk.py")
sdk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sdk)


class CombinedPreflight(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="dv-combined-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.lock = json.loads(sdk.LOCK.read_text())
        self.producer, self.patch = "1" * 40, "2" * 40
        self.libs = set()
        for lib, version in self.lock["ffmpegCandidateLibraries"].items():
            soname = f"{lib}.so.{version}"
            self.libs.add("lib/" + soname)
            self.put("lib/" + soname, "ELF test fixture")
            self.put(f"include/{lib}/version_major.h",
                     f"#define {lib.upper()}_VERSION_MAJOR {version}\n")
            self.put(f"lib/pkgconfig/{lib}.pc",
                     f"Version: {version}.0.0\nLibs: -l:{soname}\n")
        for lib in ("libmpv.so", "libc++_shared.so"):
            self.libs.add("lib/" + lib)
            self.put("lib/" + lib, "candidate marker")
        self.put("evidence/config_components.h", "#define CONFIG_DOVI_SPLIT_BSF 1\n")
        for name in ("include/mpv/client.h", "include/mpv/ohcodec_terminal.h",
                     "include/libplacebo/vulkan.h", "include/libplacebo/opengl.h",
                     "evidence/COMBINED-ELF-REPORT.json", "evidence/mpv-link.map"):
            self.put(name, "test text")
        self.put("evidence/combined-sources.lock.json", json.dumps({"source": {
            "patchRepo": {"commit": self.patch, "url": "https://github.com/yaoshining/VidAll_Player.git",
                          "patches": sdk.expected_source_patches(self.lock)}, "phase18": {"libdovi": {
                "observedCommit": self.lock["sources"]["libdovi"]["commit"]}}}}))
        self.put(sdk.RECOVERY_HEADER, (ROOT / "native/mpv/host_recovery_api.h").read_text())
        self.put(sdk.HW_OUTPUT_HEADER, (ROOT / "native/mpv/host_hw_output_api.h").read_text())
        self.put(sdk.DV_OUTPUT_HEADER, (ROOT / "native/mpv/host_dv_output_api.h").read_text())
        dv = (self.root / sdk.DV_OUTPUT_HEADER).read_bytes()
        self.put("evidence/empty.log", "")
        self.manifest = {
            "schemaVersion": 1, "id": self.lock["finalProducerPackageId"],
            "producer": "ohos_ijkplayer", "producerCommit": self.producer,
            "targetAbi": "arm64-v8a", "formalArtifactAllowed": False,
            "hostRecovery": {"abiVersion": sdk.RECOVERY_ABI, "header": sdk.RECOVERY_HEADER,
                "exports": sorted(sdk.RECOVERY), "targetRuntimeVerified": False,
                "headerSHA256": sdk.base.digest(self.root / sdk.RECOVERY_HEADER),
                "historicalPublicGitBlob": sdk.HISTORICAL_PUBLIC_BLOB,
                "historicalRequiredPublicCount": sdk.HISTORICAL_PUBLIC_COUNT},
            "hardwareOutputObservation": {"abiVersion": 65536, "header": sdk.HW_OUTPUT_HEADER,
                "headerSHA256": sdk.HW_OUTPUT_HEADER_SHA256, "headerGitBlob": sdk.HW_OUTPUT_HEADER_GIT_BLOB,
                "recordBytes": 56, "exports": sorted(sdk.HW_OUTPUT_EXPORTS), "targetRuntimeVerified": False},
            "dolbyVisionOutputObservation": {"abiVersion": 65536, "header": sdk.DV_OUTPUT_HEADER,
                "headerSHA256": hashlib.sha256(dv).hexdigest(),
                "headerGitBlob": hashlib.sha1(b"blob " + str(len(dv)).encode() + b"\0" + dv).hexdigest(),
                "recordBytes": 56, "exports": [sdk.DV_OUTPUT_EXPORT], "targetRuntimeVerified": False},
            "targetRuntimeVerified": False, "diagnosticInjection": False,
            "historicalToolchainIdentityProven": False,
            "completeSupplyChainCertification": False, "deviceAcceptanceStatus": "pending",
            "source": {"ffmpegCommit": self.lock["sources"]["ffmpeg"]["commit"],
                "version": self.lock["sources"]["ffmpeg"]["version"],
                "mpvCommit": self.lock["sources"]["mpv"]["commit"],
                "libplaceboCommit": self.lock["sources"]["libplacebo"]["commit"],
                "patchCommit": self.patch},
        }
        self.refresh()

    def put(self, name, value):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(value)

    def refresh(self):
        rows = [{"path": p.relative_to(self.root).as_posix(), "size": p.stat().st_size,
                 "sha256": sdk.base.digest(p)} for p in sorted(self.root.rglob("*"))
                if p.is_file() and p.name != "manifest.json"]
        self.manifest["files"] = rows
        self.manifest["libraries"] = [row for row in rows if row["path"] in self.libs]
        self.put("manifest.json", json.dumps(self.manifest))

    def verify(self):
        return sdk.metadata(self.root, self.manifest, self.lock, self.producer, self.patch)

    def test_good_metadata_only(self):
        self.assertEqual(len(self.verify()), 8)

    def test_dv_header_manifest_required(self):
        self.manifest["dolbyVisionOutputObservation"]["recordBytes"] = 55
        with self.assertRaises(ValueError):
            self.verify()

    def test_recovery_symbols_mandatory(self):
        sdk.check_recovery_exports(sdk.RECOVERY)
        for missing in sdk.RECOVERY:
            with self.assertRaises(ValueError):
                sdk.check_recovery_exports(sdk.RECOVERY - {missing})

    def test_private_perf_dynsym_any_library(self):
        sdk.check_private_perf_dynsym({"mpv_new_future_api", "avcodec_version@LIBAVCODEC_63"}, "libmpv.so")
        for library in ("libmpv.so", "libavcodec.so.63", "libc++_shared.so"):
            for leaked in ("pl_vidall_perf_current", "pl_vidall_perf_swap_scope@@PRIVATE_1"):
                with self.subTest(library=library, leaked=leaked), self.assertRaisesRegex(ValueError, "private libplacebo performance dynsym leaked"):
                    sdk.check_private_perf_dynsym({leaked}, library)

    def test_public_subset_and_private_exports(self):
        names = sdk.historical_public_exports()
        sdk.check_public_exports(names | {"mpv_new_future_api"})
        for missing in names:
            with self.assertRaises(ValueError):
                sdk.check_public_exports(names - {missing})
        for leaked in ("mp_host_generation", "mp_ohcodec_terminal_register", "mpv_handoff_test", "pl_vidall_perf_swap_scope", "pl_vidall_perf_current"):
            with self.assertRaises(ValueError):
                sdk.check_public_exports(names | {leaked})

    def test_cooperative_markers_require_exact_option_names_and_scheduler(self):
        markers = sdk.COOPERATIVE_CODEC_MARKERS
        codec = b"\x00".join(markers)
        mpv = b"\x00".join(sdk.COOPERATIVE_MPV_MARKERS)
        sdk.check_cooperative_markers(codec, mpv)
        for missing in markers:
            with self.assertRaises(ValueError):
                sdk.check_cooperative_markers(b"\x00".join(m for m in markers if m != missing),
                                              mpv)
        for missing in sdk.COOPERATIVE_MPV_MARKERS:
            with self.assertRaises(ValueError):
                sdk.check_cooperative_markers(codec, b"\x00".join(m for m in sdk.COOPERATIVE_MPV_MARKERS if m != missing))
        with self.assertRaises(ValueError):
            sdk.check_cooperative_markers(codec.replace(b"ohcodec_retry_pending\0",
                                          b"ohcodec_retry_pending_extra\0"), mpv)

    def test_latest_eof_perf_patch_is_exact_and_ordered_even_with_updated_hashes(self):
        path = "evidence/combined-sources.lock.json"
        original = json.loads((self.root / path).read_text())
        for operation in ("missing", "wrong_blob", "wrong_size", "wrong_lp_blob", "wrong_lp_size", "order"):
            data = json.loads(json.dumps(original))
            rows = data["source"]["patchRepo"]["patches"]
            if operation == "missing":
                rows.pop()
            elif operation == "wrong_blob":
                rows[-1]["gitBlob"] = "0" * 40
            elif operation == "wrong_size":
                rows[-1]["size"] += 1
            elif operation == "wrong_lp_blob":
                rows[-2]["gitBlob"] = "0" * 40
            elif operation == "wrong_lp_size":
                rows[-2]["size"] += 1
            else:
                rows[-1], rows[-2] = rows[-2], rows[-1]
            self.put(path, json.dumps(data))
            self.refresh()
            with self.assertRaises(ValueError):
                self.verify()

    def test_static_telemetry_markers_mandatory(self):
        markers = sdk.TELEMETRY_MARKERS
        sdk.check_telemetry_markers(b"\x00".join(markers))
        for missing in markers:
            with self.assertRaises(ValueError):
                sdk.check_telemetry_markers(b"\x00".join(m for m in markers if m != missing))

    def test_recovery_header_tamper_with_updated_hashes(self):
        self.put(sdk.RECOVERY_HEADER, "#define MPV_HOST_RECOVERY_ABI_VERSION 0x00010000u")
        self.refresh()
        with self.assertRaises(ValueError):
            self.verify()

    def test_recovery_metadata_missing(self):
        del self.manifest["hostRecovery"]
        with self.assertRaises(ValueError):
            self.verify()

    def test_old_abi_with_updated_hashes(self):
        self.put("lib/libavcodec.so.62", "old runtime")
        self.refresh()
        with self.assertRaises(ValueError):
            self.verify()

    def test_tamper(self):
        self.put("lib/libmpv.so", "replaced bytes")
        with self.assertRaises(ValueError):
            self.verify()

    def test_unlisted_file(self):
        self.put("lib/libmpv-backup.so", "unknown runtime")
        with self.assertRaises(ValueError):
            self.verify()

    def test_wrong_patch(self):
        self.manifest["source"]["patchCommit"] = "3" * 40
        with self.assertRaises(ValueError):
            self.verify()

    def test_formal_marker_rejected(self):
        self.manifest["formalArtifactAllowed"] = True
        with self.assertRaises(ValueError):
            self.verify()

    def test_link_name_must_be_exact(self):
        self.put("lib/pkgconfig/libavcodec.pc", "Version: 63.0.0\nLibs: -lavcodec\n")
        self.refresh()
        with self.assertRaises(ValueError):
            self.verify()

    def test_symlink_rejected(self):
        (self.root / "lib/libavcodec.so").symlink_to("libavcodec.so.63")
        with self.assertRaises(ValueError):
            self.verify()


if __name__ == "__main__":
    unittest.main()
