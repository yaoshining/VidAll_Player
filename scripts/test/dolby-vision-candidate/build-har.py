#!/usr/bin/env python3
"""独立 Dolby Vision HAR 候选构建。仅修改本次临时源码 overlay，不写稳定输入/签名/安装。"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shlex
import shutil
import subprocess
import tarfile
import zipfile

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
CANDIDATE = "release/inputs/004-normal-core-ffmpeg9-dovi"
STABLE = "release/inputs/004-normal-core"
OLD_ABI = {"avcodec.so.62": "avcodec.so.63", "avformat.so.62": "avformat.so.63",
           "avfilter.so.11": "avfilter.so.12", "avutil.so.60": "avutil.so.61",
           "swresample.so.6": "swresample.so.7", "swscale.so.9": "swscale.so.10"}
BUILT = {"libvidall_player_native.so", "libvidall_player_smb2.so"}


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


P = module("prepare_candidate", HERE / "prepare.py")
E = module("eval_candidate", ROOT / "scripts/test/deveco26/evaluate.py")
C = module("consumer_candidate", ROOT / "scripts/test/deveco26-gates/consumer.py")


def replace_exact(text, old, new, count=1):
    if text.count(old) != count:
        raise ValueError("unexpected candidate overlay context: " + old)
    return text.replace(old, new)


def archive_checkout(root, project, commit):
    if project.exists():
        raise ValueError("candidate project must be fresh")
    archive = project.with_suffix(".tar")
    subprocess.run(["git", "-C", str(root), "archive", "--format=tar", "--output",
                    str(archive), commit], check=True, timeout=120)
    project.mkdir()
    try:
        with tarfile.open(archive) as tf:
            for item in tf:
                parts = P.path_parts(item.name)
                if not parts:
                    continue
                dest = project.joinpath(*parts)
                if item.isdir():
                    dest.mkdir(parents=True, exist_ok=True)
                elif item.isfile():
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    with tf.extractfile(item) as src, dest.open("xb") as dst:
                        shutil.copyfileobj(src, dst)
                    dest.chmod(item.mode & 0o777)
                else:
                    raise ValueError("candidate archive contains link or special member")
    finally:
        archive.unlink()


def overlay(project, sdk, manifest):
    base = project / CANDIDATE
    base.mkdir(parents=True, exist_ok=False)
    shutil.copytree(sdk / "lib", base / "arm64-v8a", ignore=shutil.ignore_patterns("pkgconfig"))
    shutil.copytree(sdk / "include", base / "include")
    libs = {Path(x["path"]).name: x["sha256"] for x in manifest["libraries"]}
    if len(libs) != 8 or set(libs) != {"lib" + n for n in OLD_ABI.values()} | {"libmpv.so", "libc++_shared.so"}:
        raise ValueError("wrong candidate library mapping")
    transforms = []

    def transform(rel, fn):
        path = project / rel
        before = P.digest(path)
        old = path.read_text()
        new = fn(old)
        path.write_text(new)
        transforms.append({"path": rel, "beforeSHA256": before, "afterSHA256": P.digest(path)})

    def cmake(text):
        text = replace_exact(text, STABLE, CANDIDATE, 2)
        for old, new in OLD_ABI.items():
            text = replace_exact(text, old, new)
        return text

    def profile(text):
        for old, new in OLD_ABI.items():
            text = replace_exact(text, "lib" + old, "lib" + new)
        return text

    transform("packages/vidall-player/src/main/cpp/CMakeLists.txt", cmake)
    transform("packages/vidall-player/build-profile.json5", profile)
    transform("native/cmake/fixed-cxx-runtime.cmake", lambda text: replace_exact(
        text, "9b67147034bfc1d2b7b51b97b638713f90bd8ca9cf4acbcdac6cbc6d155f6042",
        libs["libc++_shared.so"]))
    # Remove old core ONLY from this disposable git archive, so it cannot be
    # accidentally selected by hidden build scripts or cached CMake paths.
    stable = project / STABLE
    if stable.is_symlink() or not stable.is_dir() or not stable.resolve().is_relative_to(project.resolve()):
        raise ValueError("invalid scratch stable input boundary")
    shutil.rmtree(stable)
    for name, want in libs.items():
        if P.digest(base / "arm64-v8a" / name) != want:
            raise ValueError("staged candidate core changed")
    physical = {p.name for p in (base / "arm64-v8a").iterdir() if p.is_file()}
    if physical != set(libs):
        raise ValueError("staged candidate includes unexpected runtime")
    return base, libs, transforms


def safe_names(names):
    if len(names) != len(set(names)):
        raise ValueError("archive duplicate members")
    for name in names:
        P.path_parts(name)


class CandidateHarMismatch(ValueError):
    def __init__(self, comparison):
        self.comparison = comparison
        super().__init__("HAR runtime differs from candidate bytes; see candidateRuntimeComparison")


def compare_candidate_runtime(actual, libs, project, base, native, bridge, work):
    expected_names = set(libs) | BUILT
    missing = sorted(expected_names - set(actual))
    extra = sorted(set(actual) - expected_names)
    changed = {}
    intermediates = project / "packages/vidall-player/build/default/intermediates"
    diagnostic = work / "strip-comparison"
    diagnostic.mkdir(exist_ok=True)
    for name, wanted in sorted(libs.items()):
        got = actual.get(name)
        if got == wanted:
            continue
        staged = base / "arm64-v8a" / name
        candidate_rows = [{"relative": p.relative_to(intermediates).as_posix(),
                           "sha256": P.digest(p), "bytes": p.stat().st_size}
                          for p in intermediates.rglob(name) if p.is_file() and not p.is_symlink()]
        strip_matches = []
        if got is not None and P.digest(staged) == wanted:
            for flag in ("--strip-all", "--strip-unneeded", "--strip-debug"):
                scratch = diagnostic / (name + "." + flag.removeprefix("--"))
                shutil.copyfile(staged, scratch)
                proc = subprocess.run([str(native / "llvm/bin/llvm-strip"), flag, str(scratch)],
                                      capture_output=True, timeout=60)
                if proc.returncode == 0 and P.digest(scratch) == got:
                    strip_matches.append(flag)
                scratch.unlink()
        changed[name] = {"manifestSHA256": wanted, "stagedSHA256": P.digest(staged),
                         "harSHA256": got, "stagedBytes": staged.stat().st_size,
                         "intermediateCandidates": candidate_rows,
                         "sdkStripExactMatches": strip_matches}
    for name in BUILT:
        path = bridge.with_name(name)
        if path.is_file() and actual.get(name) != P.digest(path):
            changed[name] = {"intermediateSHA256": P.digest(path),
                             "harSHA256": actual.get(name), "sdkStripExactMatches": []}
    report = {"missing": {name: libs.get(name) for name in missing},
              "extra": {name: actual[name] for name in extra}, "changed": changed,
              "stripRetryAllowed": bool(changed) and not missing and not extra and
                  all(name in libs and row.get("sdkStripExactMatches") for name, row in changed.items())}
    # Only candidate-relative intermediate paths and content digests, not host paths.
    print("candidateRuntimeComparison=" + json.dumps(report, sort_keys=True), flush=True)
    return report


def preserve_native_bytes(profile_path, library_names):
    """Official module nativeLib.debugSymbol.strip=false; no packaging filter.
    DevEco's exclude-only rule did NOT preserve this HAR's actual libmpv bytes.
    Set the same value at the active target config to avoid a more specific
    override; with strip=false the exclude list has inverse semantics, so omit it.
    """
    before = P.digest(profile_path)
    config = json.loads(profile_path.read_text())

    def disable(build_option):
        option = build_option.setdefault("nativeLib", {}).setdefault("debugSymbol", {})
        option["strip"] = False
        option.pop("exclude", None)

    disable(config.setdefault("buildOption", {}))
    for target in config.get("targets", []):
        if target.get("name") in {"deveco26", "default"}:
            disable(target.setdefault("config", {}).setdefault("buildOption", {}))
    # If the source has a mode-specific debug configuration, ensure the
    # active debug mode does not re-enable stripping.
    for option_set in config.get("buildOptionSet", []):
        if option_set.get("name") == "debug":
            disable(option_set)
    profile_path.write_text(json.dumps(config, ensure_ascii=False, indent=2) + "\n")
    return {"beforeSHA256": before, "afterSHA256": P.digest(profile_path),
            "strip": False, "protectedLibraries": sorted(library_names),
            "scope": "candidate module/target only; preserve original bytes"}


def har_integrity(har, libs, bridge, project, base, native, work):
    actual = {}
    recovery_core = work / "candidate-har-libmpv.so"
    codec_bytes = b""
    with tarfile.open(har, "r:*") as tf:
        entries = tf.getmembers()
        safe_names([x.name for x in entries])
        for item in entries:
            if not (item.isfile() or item.isdir()):
                raise ValueError("HAR link or special member")
            if not item.isfile() or not item.name.startswith("package/libs/"):
                continue
            prefix = "package/libs/arm64-v8a/"
            if not item.name.startswith(prefix) or "/" in item.name[len(prefix):]:
                raise ValueError("HAR wrong architecture or nested runtime")
            name = item.name[len(prefix):]
            data = tf.extractfile(item).read()
            if len(data) < 20 or data[:6] != b"\x7fELF\x02\x01" or int.from_bytes(data[18:20], "little") != 183:
                raise ValueError("HAR runtime is not ARM64 ELF: " + name)
            actual[name] = hashlib.sha256(data).hexdigest()
            if name == "libmpv.so":
                recovery_core.write_bytes(data)
            if name == "libavcodec.so.63":
                codec_bytes = data
        api = E.api_metadata(json.load(tf.extractfile("package/src/main/module.json"))["app"])
        declaration = hashlib.sha256(tf.extractfile("package/Index.d.ets").read()).hexdigest()
    if (set(actual) != set(libs) | BUILT or
        any(actual.get(n) != h for n, h in libs.items()) or
        any(not bridge.with_name(n).is_file() or actual.get(n) != P.digest(bridge.with_name(n)) for n in BUILT)):
        raise CandidateHarMismatch(compare_candidate_runtime(actual, libs, project, base, native, bridge, work))
    recovery_exports = subprocess.check_output([str(native / "llvm/bin/llvm-nm"), "-D", "--defined-only", "--format=posix", str(recovery_core)], text=True, timeout=30)
    combined = module("combined_candidate", ROOT / "native/scripts/verify-dv-combined-sdk.py")
    public_symbols = {line.split()[0] for line in recovery_exports.splitlines() if line.split()}
    combined.check_public_exports(public_symbols)
    combined.check_hw_output_exports(public_symbols)
    mpv_bytes = recovery_core.read_bytes()
    combined.check_telemetry_markers(mpv_bytes)
    combined.check_cooperative_markers(codec_bytes, mpv_bytes)
    recovery_core.unlink()
    return actual, api, declaration


def hap_integrity(hap, expected):
    with zipfile.ZipFile(hap) as z:
        safe_names(z.namelist())
        actual = {}
        for entry in z.infolist():
            if entry.is_dir() or not entry.filename.startswith("libs/"):
                continue
            prefix = "libs/arm64-v8a/"
            if not entry.filename.startswith(prefix) or "/" in entry.filename[len(prefix):]:
                raise ValueError("HAP wrong architecture or nested runtime")
            actual[entry.filename[len(prefix):]] = hashlib.sha256(z.read(entry)).hexdigest()
        if actual != expected:
            raise ValueError("independent HAP runtime differs from candidate HAR")
        E.api_metadata(json.loads(z.read("module.json"))["app"])
    return P.digest(hap)


def compile_header_bindings(project, base, cc):
    """Resolve actual compilation include tokens relative to each command's cwd."""
    project = project.resolve()
    expected = (base / "include").resolve()
    stable = (project / STABLE).resolve()
    required = {"packages/vidall-player/src/main/cpp/napi_init.cpp",
                "native/smb/mpv_smb_stream.cpp"}
    observed = {}
    for unit in json.loads(cc.read_text()):
        cwd = Path(unit["directory"]).resolve()
        path = Path(unit["file"])
        source = (path if path.is_absolute() else cwd / path).resolve()
        source_name = source.relative_to(project).as_posix()
        args = unit.get("arguments") or shlex.split(unit["command"])
        includes = []
        index = 0
        while index < len(args):
            token = args[index]
            value = None
            for flag in ("-isystem", "-iquote", "-I"):
                if token == flag:
                    index += 1
                    if index >= len(args):
                        raise ValueError("truncated compiler include argument")
                    value = args[index]
                    break
                if token.startswith(flag) and len(token) > len(flag):
                    value = token[len(flag):].removeprefix("=")
                    break
            if value:
                include = Path(value)
                includes.append((include if include.is_absolute() else cwd / include).resolve())
            index += 1
        if any(path.is_relative_to(stable) for path in includes):
            raise ValueError("candidate compiler selected old stable headers: " + source_name)
        if source_name in required:
            observed[source_name] = expected in includes
    missing = sorted(required - {name for name, ok in observed.items() if ok})
    if missing:
        raise ValueError("candidate real compiler lacks pinned header root: " + ", ".join(missing))
    return {"passed": True, "candidateHeaderRoot": CANDIDATE + "/include",
            "requiredUnits": sorted(observed), "oldStableHeadersUsed": False}


def bridge_abi(project, base, native, bridge, ninja, work, rows, env, libs):
    nm, readelf = native / "llvm/bin/llvm-nm", native / "llvm/bin/llvm-readelf"
    def cmd(name, args):
        return E.TARGET.command(name, args, project, env, work, rows, 60)
    dynamic = cmd("bridge-dynamic", [readelf, "-d", bridge])
    undef = cmd("bridge-undefined", [nm, "-D", "--undefined-only", "--format=posix", bridge])
    imports = {line.split()[0] for line in undef.splitlines() if len(line.split()) >= 2}
    cpp = {x for x in imports if x.startswith("_Z") or x.startswith(("__cxa_guard", "__cxa_throw", "__cxa_begin", "__cxa_end", "__gxx"))}
    providers = set()
    for name in sorted(libs):
        txt = cmd("exports-" + name, [nm, "-D", "--defined-only", "--format=posix",
                  base / "arm64-v8a" / name])
        providers.update(line.split()[0] for line in txt.splitlines() if len(line.split()) >= 2)
    if cpp - providers:
        raise ValueError("candidate bridge missing C++ providers: " + ",".join(sorted(cpp - providers)))
    needed = re.findall(r"Shared library: \[([^\]]+)\]", dynamic)
    if any("lib" + old in needed for old in OLD_ABI) or "libmpv.so" not in needed or "libc++_shared.so" not in needed:
        raise ValueError("bridge uses old ABI or misses candidate core/runtime")
    result = {"passed": True, "needed": needed, "allUndefined": sorted(imports)}
    smb = E.smb_abi(project, bridge, native, work, rows, env, result)
    text = ninja.read_text()
    rules = re.findall(r"^build [^\n]*libvidall_player_native\.so: CXX_SHARED_LIBRARY_LINKER__[^\n]+\n((?:  [^\n]*\n)+)", text, re.M)
    if len(rules) != 1:
        raise ValueError("missing unique bridge linker rule")
    flags = re.findall(r"^  LINK_FLAGS = (.*)$", rules[0], re.M)
    link = re.findall(r"^  LINK_LIBRARIES = (.*)$", rules[0], re.M)
    if len(flags) != 1 or len(link) != 1 or "-nostdlib++" not in shlex.split(flags[0]):
        raise ValueError("candidate bridge SDK default runtime not disabled")
    tokens = shlex.split(link[0].replace("$ ", "\\ "))
    if any(t in {"-lc++", "-lc++_shared", "-lstdc++"} for t in tokens):
        raise ValueError("candidate bridge automatically linked runtime")
    def resolve(t):
        p = Path(t)
        return (p if p.is_absolute() else ninja.parent / p).resolve()
    for name in sorted(libs):
        matching = [resolve(t) for t in tokens if t.endswith("/" + name)]
        if matching != [(base / "arm64-v8a" / name).resolve()]:
            raise ValueError("bridge linker rule not uniquely bound to " + name)
    return {"needed": needed, "smb": smb, "linkNinjaSHA256": P.digest(ninja),
            "automaticRuntimeDisabled": True}


def cleanup_projects(report, consumer_cleanup, player_cleanup):
    # 两个项目属于本次独立构建；消费者清理失败仍必须尝试播放器清理。
    try:
        if consumer_cleanup is not None:
            report["consumerCleanup"] = consumer_cleanup()
    finally:
        report["playerCleanup"] = player_cleanup()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--sdk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--studio", type=Path, required=True)
    p.add_argument("--wrapper", type=Path, required=True)
    p.add_argument("--common", type=Path, required=True)
    a = p.parse_args()
    out, sdk, studio = a.out.resolve(), a.sdk.resolve(strict=True), a.studio.resolve(strict=True)
    if out.is_relative_to(ROOT) or out.exists():
        raise ValueError("candidate output must be a fresh external directory")
    out.mkdir(parents=True)
    work = out / "work"
    work.mkdir()
    candidate_lock = json.loads(P.LOCK.read_text())
    if P.digest(sdk / "manifest.json") != candidate_lock["manifestSHA256"]:
        raise ValueError("producer manifest identity changed before HAR")
    native = studio / "Contents/sdk/default/openharmony/native"
    readelf, nm = native / "llvm/bin/llvm-readelf", native / "llvm/bin/llvm-nm"
    abi = P.verify(sdk, candidate_lock, str(readelf), str(nm))
    if not abi.get("combinedCandidateAbiVerified"):
        raise ValueError("candidate native gate not passed")
    source = subprocess.check_output(["git", "-C", str(ROOT), "rev-parse", "HEAD"], text=True).strip()
    if subprocess.check_output(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"]):
        raise ValueError("B checkout tracked files dirty")
    project = out / "project"
    archive_checkout(ROOT, project, source)
    manifest = json.loads((sdk / "manifest.json").read_text())
    base, libs, transforms = overlay(project, sdk, manifest)
    lock = json.loads(E.toolchain_lock_path().read_text())
    E.preflight(studio, a.wrapper, a.common, lock, platform.machine())
    E.TARGET.sdk_identity(native, lock["native"])
    node = studio / "Contents/tools/node/bin/node"
    rows = []
    env = E.child_environment(dict(os.environ), node, studio, out / "player")
    consumer_env = None
    consumer_project = out / "consumer/project"
    report = {"passed": False, "candidate": True, "formalArtifactAllowed": False,
              "targetRuntimeVerified": False, "sourceCommit": source,
              "producerCommit": candidate_lock["producerCommit"],
              "producerArtifactId": candidate_lock["artifactId"],
              "producerManifestSHA256": candidate_lock["manifestSHA256"],
              "producerPatchCommit": candidate_lock["patchCommit"], "overlay": transforms}
    try:
        E.resolve_cli(node, a.wrapper, a.common, project, env, work, rows)
        def build_once(prefix):
            for label, args in ((prefix + "-clean", ["build", "clean"]),
                                (prefix + "-har", ["build", "--modules", "vidall_player@deveco26"])):
                output = E.TARGET.command(label, [node, a.wrapper, *args], project, env, work, rows, 1200)
                selected, _ = E.TARGET.selected_studio(output)
                if Path(selected).resolve() != studio:
                    raise ValueError("candidate build SDK changed")
                if label.endswith("-clean"):
                    if list((project / "packages/vidall-player/build").rglob("*.har")):
                        raise ValueError("candidate clean left stale HAR")
                    if prefix != "candidate":
                        # Only the generated target folder in our disposable source project.
                        generated = project / "packages/vidall-player/.cxx/default/deveco26"
                        if generated.is_symlink() or not generated.resolve().is_relative_to(project.resolve()):
                            raise ValueError("unsafe scratch generated path")
                        if generated.exists():
                            shutil.rmtree(generated)
            output = project / "packages/vidall-player/build/default/outputs/deveco26"
            har_files = list(output.glob("*.har"))
            if len(har_files) != 1:
                raise ValueError("candidate build did not produce unique HAR")
            har = har_files[0]
            intermediates = project / "packages/vidall-player/build/default/intermediates"
            # With strip disabled the SDK may keep libs/cmake instead of
            # writing stripped_native_libs. Require actual freshly built bridge
            # and private SMB siblings, still verify exact HAR output bytes.
            choices = [intermediates / group / tail / "libvidall_player_native.so"
                       for group, tail in (("stripped_native_libs", "deveco26/arm64-v8a"),
                                           ("libs", "deveco26/arm64-v8a"),
                                           ("cmake", "deveco26/obj/arm64-v8a"))]
            bridge = next((x for x in choices if x.is_file() and
                           x.with_name("libvidall_player_smb2.so").is_file()), choices[0])
            cc = project / "packages/vidall-player/.cxx/default/deveco26/debug/arm64-v8a/compile_commands.json"
            compiled = E.TARGET.compiled_sources(project, cc, native)
            report["compileHeaderBindings"] = compile_header_bindings(project, base, cc)
            required = {"packages/vidall-player/src/main/cpp/napi_init.cpp",
                        "native/runtime/process_runtime.cpp", "native/smb/mpv_smb_stream.cpp"}
            if not required.issubset({x["source"] for x in compiled}):
                raise ValueError("missing actual candidate bridge compile units")
            return har, bridge, cc, compiled

        # Previous real iMac run 52087663865/job/161058906724 proved exactly
        # one changed library: original A libmpv 3ede673a... -> HAR 652bcf29...
        # matched SDK --strip-all byte-for-byte; no missing/extra library.
        # Module debugSymbol.exclude retry did not preserve bytes. Use the
        # documented strip=false explicitly in this isolated candidate only.
        preserve = preserve_native_bytes(project / "packages/vidall-player/build-profile.json5", libs)
        report["preserveProducerBinaries"] = preserve
        transforms.append({"path": "packages/vidall-player/build-profile.json5",
                           "beforeSHA256": preserve["beforeSHA256"], "afterSHA256": preserve["afterSHA256"],
                           "reason": "official strip=false after real strip-only evidence; CI 52087663865"})
        har, bridge, cc, compiled = build_once("candidate")
        try:
            actual, api, declaration = har_integrity(har, libs, bridge, project, base, native, work)
        except CandidateHarMismatch as mismatch:
            report["runtimeComparisonAfterExplicitPreserve"] = mismatch.comparison
            raise
        report.update({"harSHA256": P.digest(har), "libraries": actual, "publicDeclarationSHA256": declaration,
                       "api": api, "compiledSources": compiled,
                       "bridgeAbi": bridge_abi(project, base, native, bridge, cc.parent / "build.ninja",
                                              work, rows, env, libs)})
        # Separate unsigned consumer uses only the candidate HAR, no signing/HDC.
        consumer_env = E.child_environment(dict(os.environ), node, studio, out / "consumer")
        dest = C.prepare_project(project, consumer_project, har)
        report["consumerPreserveBinaries"] = preserve_native_bytes(consumer_project / "entry/build-profile.json5", actual)
        C.verify_har_digest(dest, report["harSHA256"])
        for label, args in (("candidate-consumer-clean", ["build", "clean"]),
                            ("candidate-consumer-build", ["build", "--modules", "entry@default"])):
            text = E.TARGET.command(label, [node, a.wrapper, *args], consumer_project,
                                    consumer_env, work, rows, 1200)
            selected, _ = E.TARGET.selected_studio(text)
            if Path(selected).resolve() != studio:
                raise ValueError("consumer mixed SDK")
        report["consumerDependency"] = C.installed_identity(consumer_project, actual, dest)
        haps = list((consumer_project / "entry/build/default/outputs/default").glob("*-unsigned.hap"))
        if len(haps) != 1:
            raise ValueError("missing independent unsigned consumer HAP")
        report["independentConsumerUnsignedHapSHA256"] = hap_integrity(haps[0], actual)
        C.verify_har_digest(dest, report["harSHA256"])
        C.verify_har_digest(har, report["harSHA256"])
        report["consumerVerified"] = True
        for name, want in libs.items():
            if P.digest(base / "arm64-v8a" / name) != want or P.digest(sdk / "lib" / name) != want:
                raise ValueError("candidate inputs altered during build")
        E.preflight(studio, a.wrapper, a.common, lock, platform.machine())
        if subprocess.check_output(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"]):
            raise ValueError("B tracked source was modified")
        report["passed"] = True
    finally:
        try:
            consumer_cleanup = ((lambda: C.stop_project(consumer_project, consumer_env, studio, work, rows))
                                if consumer_env is not None and consumer_project.is_dir() else None)
            cleanup_projects(report, consumer_cleanup,
                             lambda: C.stop_project(project, env, studio, work, rows, "candidate-player"))
        except Exception:
            report["passed"] = False
            raise
        finally:
            (work / "result.json").write_text(json.dumps(report, indent=2) + "\n")
    if not report["passed"]:
        raise ValueError("candidate HAR not verified")
    artifact = out / "artifact"
    artifact.mkdir()
    shutil.copyfile(har, artifact / "vidall-player-dv-candidate.har")
    if P.digest(artifact / "vidall-player-dv-candidate.har") != report["harSHA256"]:
        raise ValueError("candidate HAR copy SHA mismatch")
    (artifact / "handoff.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
