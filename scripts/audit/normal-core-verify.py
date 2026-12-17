#!/usr/bin/env python3
"""核验无 Samba 的 ARM64 输入、来源/许可证和实际 ELF；不代表设备验收。"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT/'scripts/test/cloud-build/producer-input-lock.json'
DEFAULT = ROOT/'release/inputs/004-normal-core'
FF_NAMES = {'libavcodec.so.62', 'libavfilter.so.11', 'libavformat.so.62', 'libavutil.so.60', 'libswresample.so.6', 'libswscale.so.9'}
UNCHANGED = {'libmpv.so', 'libc++_shared.so'}
NAMES = FF_NAMES | UNCHANGED
MIN_EXPORTS = {'libmpv.so': {'mpv_create', 'mpv_initialize', 'mpv_client_api_version', 'mpv_stream_cb_add_ro',
    'mpv_ohcodec_terminal_api_version', 'mpv_ohcodec_terminal_register', 'mpv_ohcodec_terminal_enable',
    'mpv_ohcodec_terminal_snapshot', 'mpv_host_recovery_api_version', 'mpv_host_recovery_generation',
    'mpv_host_recovery_audio_pending', 'mpv_host_recovery_stop_audio', 'mpv_host_loadfile_async', 'mpv_host_fault_snapshot'},
    'libavformat.so.62': {'ohcodec_smb_runtime_configure_v1@@LIBAVFORMAT_62'}}
FF_VERSION = re.compile(r'@(?:LIBAV(?:CODEC|FORMAT|UTIL|FILTER)|LIBSW(?:SCALE|RESAMPLE))_\d+$')
SAMBA = re.compile(r'libsmbclient|\bsmb://|\bsamba\b|\bsmbc_|\btevent(?:_|\b)|\btalloc(?:_|\b)|\bkrb5(?:_|\b)|\blib(?:talloc|tevent|ndr|krb5)|bad talloc magic', re.I)
SDK_TOOLS = Path('/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/native/llvm/bin')


def sha(path):
    with path.open('rb') as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(1024*1024), b''):
            digest.update(block)
    return digest.hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_json(path):
    return json.loads(path.read_text())


def file_at(base, name):
    rel = PurePosixPath(name)
    require(rel.parts and not rel.is_absolute() and '..' not in rel.parts and rel.as_posix() == name,
            '输入路径越界 '+name)
    path = base
    for part in rel.parts:
        path /= part
        require(not path.is_symlink(), '拒绝输入符号链接 '+name)
    require(path.is_file(), '输入缺失 '+name)
    return path


def inventory(base, manifest, lock):
    require(manifest['schemaVersion'] == 1 and manifest['id'] == lock['acceptedDelivery'] and
            manifest['architecture'] == 'arm64-v8a' and manifest['formalArtifactAllowed'] is False,
            '输入架构/交付身份不符')
    require(manifest['resources'] == [] and 'ffmpegRecoveryMerge' not in manifest,
            '不能保留 Samba 资源或冒用历史 FFmpeg 合并记录')
    require(manifest['compileDefinitions'] == ['MP_OHCODEC_HANDOFF_TRACE=1'] and
            manifest['compileDefinitionsScope'] == 'libmpv.so' and manifest['ffmpegCompileDefinitions'] == [],
            '编译宏或作用范围不符')
    member_hashes = {'manifest.json': lock['files']['manifest.json']}
    prefixes = {'libraries': 'arm64-v8a/', 'headers': 'include/', 'evidence': 'provenance/', 'licenses': 'licenses/'}
    for category, prefix in prefixes.items():
        require(manifest[category], category+' 不得为空')
        for row in manifest[category]:
            rel = row['path']
            require(rel.startswith(prefix) and rel not in member_hashes, '重复或越界成员 '+rel)
            path = file_at(base, rel)
            require(path.stat().st_size == row['size'] and sha(path) == row['sha256'], '输入字节漂移 '+rel)
            member_hashes[rel] = row['sha256']
    libs = {Path(r['path']).name: r for r in manifest['libraries']}
    require(set(libs) == NAMES and len(manifest['libraries']) == len(NAMES), 'ARM64 八库集合不符')
    header_names = {r['path'] for r in manifest['headers']}
    require({'include/mpv/client.h', 'include/mpv/render.h', 'include/mpv/render_gl.h', 'include/mpv/stream_cb.h',
             'include/mpv/ohcodec_terminal.h', 'include/libavformat/ohcodec_smb_runtime.h'} <= header_names, '关键头缺失')
    checksums = {}
    for line in file_at(base, 'SHA256SUMS').read_text().splitlines():
        match = re.fullmatch(r'([0-9a-f]{64})  (.+)', line)
        require(match and match[2] not in checksums, '生产者 SHA256SUMS 格式或成员重复')
        checksums[match[2]] = match[1]
    require(checksums == member_hashes, '生产者 SHA256SUMS 与 manifest 不一致')
    require({p.relative_to(base).as_posix() for p in base.rglob('*') if p.is_file() or p.is_symlink()}
            - {'README.md', 'SHA256SUMS'} == set(member_hashes), '存在未锁定或缺失的输入文件')
    indexed = read_json(base/'licenses/index.json')['files']
    require(indexed == [r for r in manifest['licenses'] if r['path'] != 'licenses/index.json'], '许可证索引不完整')
    return libs


def configuration(base):
    folder = base/'provenance/ffmpeg-build'
    def value(file, key, expected):
        values = re.findall(r'^#define '+key+r'\s+([01])\s*$', file, re.M)
        require(values and set(values) == {expected}, 'FFmpeg 配置不符 '+key)
    config = (folder/'config.h').read_text()
    value(config, 'CONFIG_LIBSMBCLIENT', '0')
    value(config, 'CONFIG_GNUTLS', '1')
    components = (folder/'config_components.h').read_text()
    value(components, 'CONFIG_LIBSMBCLIENT_PROTOCOL', '0')
    for key in ('HTTP_PROTOCOL', 'HTTPS_PROTOCOL', 'TLS_PROTOCOL', 'HLS_DEMUXER'):
        value(components, 'CONFIG_'+key, '1')
    protocols = set(re.findall(r'&ff_(\w+)_protocol\b', (folder/'protocol_list.c').read_text()))
    require({'http','https','tls'} <= protocols and not protocols & {'smb', 'libsmbclient'}, '实际协议注册清单不符')


def provenance(base, manifest, lock, libs):
    evidence = lock['acceptanceEvidence']
    require(manifest['producerBinding'] == 'provenance/source-lock.json' and
            manifest['ffmpegRecovery'] == 'provenance/ffmpeg-recovery-sdk.json' and
            manifest['compileEvidence'] == 'provenance/normal-compile-binding.json', '来源指针不符')
    source = read_json(base/manifest['producerBinding'])
    require(source['producer'] == evidence['producerRepository'] and source['producerCommit'] == evidence['producerCommit'] and
            source['buildOrigin'] == 'local', 'FFmpeg 生产者不符')
    historical = source['unchangedPlayerInputs']
    require(historical['playerCommit'] == evidence['baselinePlayerCommit'] and
            set(historical['libraries']) == UNCHANGED, '历史输入仅适用于复用的库')
    baseline = evidence['baselineLibraries']
    require(all(libs[n]['sha256'] == baseline[n]['sha256'] for n in UNCHANGED), 'libmpv 或固定 C++ ABI 字节漂移')
    ff = source['ffmpegRuntime']
    sdk = base/manifest['ffmpegRecovery']
    report = base/'provenance/ffmpeg-recovery-compatibility.json'
    require(ff['manifest'] == sdk.name and sha(sdk) == ff['manifestSHA256'] and
            ff['compatibility'] == report.name and sha(report) == ff['compatibilitySHA256'], '新 SDK 或兼容记录绑定不符')
    sdk_manifest = read_json(sdk)
    require(sdk_manifest['id'] == 'phase30-close-recovery-no-smb' and sdk_manifest['diagnosticInjection'] is False and
            sdk_manifest['buildOrigin'] == 'local', 'FFmpeg SDK 配置不符')
    sdk_hashes = {Path(r['path']).name: r['sha256'] for r in sdk_manifest['files'] if r['path'].startswith('lib/')}
    require(all(sdk_hashes.get(n) == libs[n]['sha256'] for n in FF_NAMES), '六库未绑定生产者 SDK')
    reports = read_json(report)
    require(reports['mpvRebuilt'] is False and reports['targetRuntimeVerified'] is False, '不能借历史证据声明新核心真机通过')
    rows = {r['name']: r for r in reports['libraries']}
    require(set(rows) == NAMES and len(reports['libraries']) == len(NAMES), '兼容报告库集合不符')
    for name, row in rows.items():
        require(row['sha256'] == libs[name]['sha256'] and row['size'] == libs[name]['size'] and
                row['previousSHA256'] == baseline[name]['sha256'] and row['previousBytes'] == baseline[name]['size'] and
                row['sambaMarkers'] == [], '兼容报告身份不符 '+name)
    compile_evidence = read_json(base/manifest['compileEvidence'])
    macros = compile_evidence['observedMacros']
    require(compile_evidence['mpvLibrarySHA256'] == libs['libmpv.so']['sha256'] and
            macros == {'TRACE': True, 'TEST': False, 'DIAGNOSTIC': False, 'EXPERIMENT': False, 'RETURN_REPLACEMENT': False},
            '历史 mpv 编译绑定不符')
    return rows


def tool(name):
    return os.environ.get(name.replace('-', '_').upper()) or shutil.which(name) or str(SDK_TOOLS/name)


def command(*args):
    return subprocess.check_output(args, text=True, errors='replace', timeout=40)


def symbols(path, mode):
    return {tuple(line.split()[:2]) for line in command(tool('llvm-nm'), '-D', mode, '--format=posix', path).splitlines() if line.strip()}


def verify_elf(base, lock, rows, required):
    exports, imports = {}, {}
    for name in sorted(NAMES):
        path = base/'arm64-v8a'/name
        dump = command(tool('llvm-readelf'), '-h', '-d', path)
        require(all(re.search(x, dump) for x in (r'Class:\s+ELF64', r'Machine:\s+AArch64', r'Type:\s+DYN', r'Data:.*little endian')),
                'ELF 不属于 ARM64 '+name)
        soname = re.findall(r'\(SONAME\).*?\[([^\]]+)\]', dump)
        needed = set(re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', dump))
        require(soname == [name] == rows[name]['soname'] and needed == set(rows[name]['needed']) and
                not re.search(r'\((RPATH|RUNPATH)\)', dump), 'ELF SONAME/依赖不符 '+name)
        defined = symbols(path, '--defined-only')
        undefined = symbols(path, '--undefined-only')
        digest = hashlib.sha256(('\n'.join(sorted(' '.join(pair) for pair in defined))+'\n').encode()).hexdigest()
        require(digest == lock['acceptanceEvidence']['baselineLibraries'][name]['exportSetSHA256'] and
                len(defined) == rows[name]['exportCount'], 'ELF 版本化导出较旧版漂移 '+name)
        defined_names = {s for s, _ in defined}
        require(MIN_EXPORTS.get(name, set()) <= defined_names and
                set(required.get(name, [])) <= {s.split('@')[0] for s in defined_names}, '最低 ABI 缺失 '+name)
        undefined_names = {s for s, _ in undefined}
        require(not any(SAMBA.search(s) for s in defined_names | undefined_names | needed), 'ELF 含 Samba 符号 '+name)
        # 仅允许生产者报告中逐字归因的无关字面量（如 ID3 曲风 Samba）。
        if name == 'libavformat.so.62':
            allowed = rows[name]['unrelatedLiterals']
            require(not any(SAMBA.search(s) and s not in allowed for s in command('strings', '-a', path).splitlines()),
                    'libavformat 含 Samba 字符串')
        if name == 'libmpv.so':
            require({'OH_AudioStreamBuilder_SetRendererCallback', 'OH_GetSdkApiVersion'} <= undefined_names and
                    'OH_AudioStreamBuilder_SetRendererInterruptCallback' not in undefined_names, '旧系统音频入口改变')
        exports[name] = {s.replace('@@','@') for s in defined_names}
        imports[name] = {s for s in undefined_names if FF_VERSION.search(s)}
        require(len(imports[name]) == rows[name]['ffmpegImportCount'], '版本化 FFmpeg 导入计数不符 '+name)
    for name, symbols_needed in imports.items():
        resolved = set().union(*(exports.get(lib, set()) for lib in rows[name]['needed']))
        require(not symbols_needed - resolved, 'FFmpeg 版本化导入无法解析 '+name)


def verify(base, manifest=None, source_archive=None):
    try:
        lock = read_json(LOCK)
        if source_archive is not None:
            require(sha(source_archive) == lock['acceptanceEvidence']['archiveSHA256'], '生产者归档 SHA-256 不符')
        require((base/'manifest.json').is_file(), '清单缺失')
        for name, digest in lock['files'].items():
            require(sha(file_at(base, name)) == digest, '封存身份不匹配 '+name)
        actual = read_json(base/'manifest.json')
        require(manifest is None or manifest == actual, '调用方提供的 manifest 与锁定清单不符')
        libs = inventory(base, actual, lock)
        rows = provenance(base, actual, lock, libs)
        configuration(base)
        verify_elf(base, lock, rows, actual['requiredExports'])
    except (ValueError, KeyError, TypeError, OSError, subprocess.SubprocessError) as error:
        return [str(error)]
    return []


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path, nargs='?', default=DEFAULT)
    parser.add_argument('--source-archive', type=Path)
    parser.add_argument('--verify-external', action='store_true', help='要求提供原始生产者归档')
    args = parser.parse_args()
    archive = args.source_archive
    if args.verify_external and archive is None:
        value = os.environ.get('VIDALL_NO_SMB_CORE_ARCHIVE')
        if not value:
            parser.error('--verify-external 需 --source-archive 或 VIDALL_NO_SMB_CORE_ARCHIVE')
        archive = Path(value)
    errors = verify(args.base, source_archive=archive)
    print(json.dumps({'passed': not errors, 'errors': errors}, ensure_ascii=False, indent=2))
    raise SystemExit(bool(errors))
