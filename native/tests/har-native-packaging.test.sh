#!/usr/bin/env bash
# HAR 内部 native packaging 的静态回归门禁；运行时装入另由 consumer 构建和设备日志取证。
set -euo pipefail

readonly ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
fail() { echo "测试失败：$*" >&2; exit 1; }
require_file() { [ -f "$1" ] || fail "缺少 $1"; }
require_contains() { rg -q --fixed-strings "$2" "$1" || fail "$1 缺少：$2"; }

CMAKE="$ROOT/packages/vidall-player/src/main/cpp/CMakeLists.txt"
SOURCE="$ROOT/packages/vidall-player/src/main/cpp/napi_init.cpp"
TYPES="$ROOT/packages/vidall-player/src/main/cpp/types/libvidall_player_native/index.d.ts"
MANIFEST="$ROOT/packages/vidall-player/src/main/cpp/types/libvidall_player_native/oh-package.json5"
BRIDGE="$ROOT/packages/vidall-player/src/main/ets/native/harNativePackagingProbe.ets"
ENTRY="$ROOT/packages/vidall-player/Index.ets"
BUILD_PROFILE="$ROOT/packages/vidall-player/build-profile.json5"

require_file "$CMAKE"
require_file "$SOURCE"
require_file "$TYPES"
require_file "$MANIFEST"
require_file "$BRIDGE"
require_contains "$BUILD_PROFILE" '"externalNativeOptions"'
require_contains "$BUILD_PROFILE" '"librariesInfo"'
require_contains "$BUILD_PROFILE" '"name": "libvidall_player_native.so"'
require_contains "$BUILD_PROFILE" '"libmpv.so"'
require_contains "$CMAKE" 'add_library(vidall_player_native SHARED'
require_contains "$CMAKE" 'libace_napi.z.so'
require_contains "$CMAKE" 'VIDALL_MPV_AVAILABLE=1'
require_contains "$SOURCE" 'NAPI_MODULE(vidall_player_native, Init)'
require_contains "$SOURCE" 'mpv_create()'
require_contains "$SOURCE" 'mpv_initialize'
require_contains "$SOURCE" 'bool perfObservation = false'
require_contains "$SOURCE" 'if (perfObservation && mpv_set_option_string(player_.get(), "vidall-perf-observation", "yes") < 0)'
require_contains "$SOURCE" 'napi_get_value_bool(env, args[6], &perfObservation)'
require_contains "$SOURCE" 'mpv_set_option_string(player_.get(), "allow-delayed-peak-detect", "yes") < 0'
require_contains "$SOURCE" 'ReadString(env, args[7], hdrPeakTiming)'
require_contains "$SOURCE" 'CreateSession'
require_contains "$SOURCE" 'ReleaseSession'
require_contains "$MANIFEST" '"name": "libvidall_player_native.so"'
require_contains "$TYPES" "createSession(fontsDir?: string, hwdec?: string, toneMapping?: string, hdrComputePeak?: string, playbackMode?: 'standard' | 'compatible', runtimeGeneration?: number, perfObservation?: boolean, hdrPeakTiming?: 'same-frame' | 'delayed'): Promise<NativeSessionResult>;"
require_contains "$TYPES" 'releaseSession(handle: number): Promise<NativeSessionResult>;'
require_contains "$BRIDGE" "from 'libvidall_player_native.so'"
NATIVE_BRIDGE="$ROOT/packages/vidall-player/src/main/ets/native/nativeBridge.ets"
require_contains "$NATIVE_BRIDGE" 'createNativePlayerBridge'
require_contains "$NATIVE_BRIDGE" 'perfObservation: boolean = false'
require_contains "$NATIVE_BRIDGE" 'NativePlayerBridge'
require_contains "$NATIVE_BRIDGE" 'release(): Promise<void>'
for forbidden in 'libvidall_player_native' 'NativePackagingProbe' 'napi'; do
  ! rg -q --fixed-strings "$forbidden" "$ENTRY" || fail "公开入口泄露内部符号：$forbidden"
done

# --artifacts 必须显式提供同一次构建的 HAR 与独立 consumer unsigned HAP；不猜旧产物路径。
if [ "${1:-}" = "--artifacts" ]; then
  [ "$#" -eq 3 ] || fail "用法：--artifacts <current.har> <consumer-unsigned.hap>"
  python3 -B "$ROOT/native/tests/har-native-packaging.py" --har "$2" --hap "$3"
elif [ "$#" -ne 0 ]; then
  fail "不支持的参数"
fi
