#!/usr/bin/env bash
# 校验正在交付的旧源码，另派生修复候选；不会替换冻结的 libmpv.so。
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
source="$(cd "${1:?需提供锁定的 mpv Git checkout}" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
python3 -B "$root/native/scripts/prepare-audio-ci-input.py" --source "$source" --output "$work/legacy"
python3 -B "$root/native/tests/host-survival/audio-pause.test.py" "$work/legacy" --expect-legacy
cp -R "$work/legacy" "$work/candidate"
patch="$root/native/patches/phase30/0016-guard-ohaudio-pause.patch"
(cd "$work/candidate"; GIT_CEILING_DIRECTORIES="$work" git apply --check "$patch"; GIT_CEILING_DIRECTORIES="$work" git apply "$patch")
python3 -B "$root/native/tests/host-survival/audio-pause.test.py" "$work/candidate"
for test in audio-control audio-clock audio-lifecycle audio-close-order; do
  python3 -B "$root/native/tests/host-survival/$test.test.py" "$work/candidate"
done
