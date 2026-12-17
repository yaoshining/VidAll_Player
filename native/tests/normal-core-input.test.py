#!/usr/bin/env python3
"""固定无 Samba 交付的正例、篡改反例与独立 ELF 门禁。"""
import copy
import importlib.util
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('audit', ROOT/'scripts/audit/normal-core-verify.py')
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)
BASE = audit.DEFAULT


class BindingTests(unittest.TestCase):
    def test_actual_current_inputs(self):
        self.assertEqual(audit.verify(BASE), [])

    def test_absent_manifest_and_wrong_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(audit.verify(Path(tmp)), ['清单缺失'])
            archive = Path(tmp)/'archive.tar.gz'
            archive.write_bytes(b'not the producer asset')
            self.assertIn('生产者归档 SHA-256 不符', audit.verify(BASE, source_archive=archive))

    def test_mutated_manifest_rejected(self):
        actual = audit.read_json(BASE/'manifest.json')
        for change in [lambda d: d.update(resources=[{'path': 'resources/smb.conf'}]),
                       lambda d: d.update(ffmpegRecoveryMerge='provenance/ffmpeg-recovery-merge.json'),
                       lambda d: d.update(formalArtifactAllowed=True),
                       lambda d: d['libraries'].pop(),
                       lambda d: d['headers'].clear(),
                       lambda d: d['compileDefinitions'].append('MP_OHCODEC_DIAGNOSTIC=1')]:
            mutated = copy.deepcopy(actual)
            change(mutated)
            self.assertNotEqual(audit.verify(BASE, mutated), [])

    def test_byte_and_unlisted_file_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp)/'core'
            shutil.copytree(BASE, target)
            for name in ['arm64-v8a/libavformat.so.62', 'licenses/index.json', 'provenance/source-lock.json',
                         'provenance/ffmpeg-recovery-sdk.json', 'provenance/ffmpeg-recovery-compatibility.json',
                         'include/mpv/stream_cb.h']:
                with self.subTest(name=name):
                    file = target/name
                    original = file.read_bytes()
                    file.write_bytes(original + b'changed')
                    self.assertTrue(any(name in e for e in audit.verify(target)))
                    file.write_bytes(original)
            extra = target/'smb.conf'
            extra.write_text('旧资源')
            self.assertIn('存在未锁定或缺失的输入文件', audit.verify(target))
            extra.unlink()
            header = target/'include/mpv/client.h'
            header.unlink()
            header.symlink_to(BASE/'include/mpv/client.h')
            self.assertTrue(any('符号链接' in e for e in audit.verify(target)))

    def test_configuration_without_formats_or_with_samba_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp)
            folder = target/'provenance/ffmpeg-build'
            shutil.copytree(BASE/'provenance/ffmpeg-build', folder)
            for file, old, new in [('config.h', 'CONFIG_LIBSMBCLIENT 0', 'CONFIG_LIBSMBCLIENT 1'),
                                   ('config.h', 'CONFIG_GNUTLS 1', 'CONFIG_GNUTLS 0'),
                                   ('config_components.h', 'CONFIG_HLS_DEMUXER 1', 'CONFIG_HLS_DEMUXER 0'),
                                   ('protocol_list.c', '&ff_https_protocol', '&ff_libsmbclient_protocol')]:
                original = (folder/file).read_text()
                mutated = original.replace(old, new)
                self.assertNotEqual(original, mutated)
                (folder/file).write_text(mutated)
                with self.subTest(key=old), self.assertRaises(ValueError):
                    audit.configuration(target)
                (folder/file).write_text(original)

    def test_elf_export_drift_is_not_accepted_by_a_rehashed_manifest(self):
        real = audit.symbols
        def without_callback(path, mode):
            symbols = real(path, mode)
            if path.name == 'libmpv.so' and mode == '--defined-only':
                return {pair for pair in symbols if pair[0] != 'mpv_stream_cb_add_ro'}
            return symbols
        with patch.object(audit, 'symbols', side_effect=without_callback):
            self.assertIn('ELF 版本化导出较旧版漂移 libmpv.so', audit.verify(BASE))

    def test_unresolved_versioned_import_rejected(self):
        real = audit.symbols
        def with_unresolved(path, mode):
            symbols = real(path, mode)
            if path.name == 'libmpv.so' and mode == '--undefined-only':
                symbols.remove(('av_base64_encode@LIBAVUTIL_60', 'U'))
                symbols.add(('unresolved_vidall_test@LIBAVUTIL_60', 'U'))
            return symbols
        with patch.object(audit, 'symbols', side_effect=with_unresolved):
            self.assertIn('FFmpeg 版本化导入无法解析 libmpv.so', audit.verify(BASE))

    def test_legacy_interrupt_imports_preserved(self):
        real = audit.symbols
        def without_interrupt(path, mode):
            symbols = real(path, mode)
            if path.name == 'libmpv.so' and mode == '--undefined-only':
                symbols = {pair for pair in symbols if pair[0] != 'OH_AudioStreamBuilder_SetRendererCallback'}
            return symbols
        with patch.object(audit, 'symbols', side_effect=without_interrupt):
            self.assertIn('旧系统音频入口改变', audit.verify(BASE))


if __name__ == '__main__':
    unittest.main()
