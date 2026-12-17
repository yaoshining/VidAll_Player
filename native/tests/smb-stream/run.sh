#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
tar -xzf "$root/native/smb/libsmb2-7.0.0.tar.gz" -C "$work"
flags=(-g -std=c++17 -Wall -Wextra -Werror -pthread)
if [[ "${VIDALL_SMB_SANITIZERS:-0}" == 1 ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer)
fi
"${CXX:-clang++}" "${flags[@]}" -I "$root/native/smb" -I "$root/release/inputs/004-normal-core/include" \
  -I "$work/libsmb2/include" "$root/native/tests/smb-stream/stream.test.cpp" "$root/native/smb/mpv_smb_stream.cpp" \
  -o "$work/stream-test"
"$work/stream-test"
