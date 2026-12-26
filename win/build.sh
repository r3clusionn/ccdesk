#!/bin/sh
# Cross-compiles ccdesk.exe on Linux. TC is the folder of llvm-mingw.
set -e
cd "$(dirname "$0")/.."
if [ ! -d build-win ]; then
  mkdir build-win
  sed "s|@TC@|${TC:?set TC to the llvm-mingw folder}|" win/cross.ini.in > build-win/cross.ini
  meson setup build-win --cross-file build-win/cross.ini
fi
exec ninja -C build-win "$@"
