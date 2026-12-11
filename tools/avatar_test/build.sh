#!/bin/sh
# Builds avatar_test natively (default) or for Windows: ./build.sh windows
set -e
here=$(cd "$(dirname "$0")" && pwd)
root="$here/../.."
if [ "$1" = windows ]; then CC=x86_64-w64-mingw32-gcc-posix; CXX=x86_64-w64-mingw32-g++-posix; OUT=avatar_test.exe; EXTRA="-static"; else CC=${CC:-cc}; CXX=${CXX:-c++}; OUT=avatar_test; EXTRA=""; fi
obj=$(mktemp -d)
$CC -O2 -DHAVE_CONFIG_H -I"$root/third_party/mspack" -c "$root/third_party/mspack/lzxd.c" -o "$obj/lzxd.o"
$CXX -O2 -std=c++17 -I"$root/src" -I"$root/third_party/mspack" -DHAVE_CONFIG_H \
  "$here/avatar_test.cc" "$here/lzx_shim.cc" \
  "$root/src/xenia/ui/avatar/avatar_data.cc" "$root/src/xenia/ui/avatar/avatar_compose.cc" \
  "$root/src/xenia/ui/avatar/system_update.cc" "$obj/lzxd.o" $EXTRA -o "$here/$OUT"
rm -rf "$obj"
echo "built $here/$OUT"
