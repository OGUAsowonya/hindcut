#!/bin/sh
# Builds the Windows program from Linux with mingw-w64.
set -e
cd "$(dirname "$0")"; mkdir -p out
x86_64-w64-mingw32-windres -I recorder recorder/app.rc -O coff -o out/app.res
x86_64-w64-mingw32-g++-posix -std=c++20 -O2 -Wall -Wextra -Wno-unknown-pragmas -Wno-cast-function-type -Wno-missing-field-initializers -municode -mwindows -static -s \
  recorder/main.cpp out/app.res -o "out/Hindcut.exe" \
  -ld3d11 -ldxgi -lmfreadwrite -lmfplat -lmf -lmfuuid -lole32 -loleaut32 -lruntimeobject -lwinmm -ldwmapi -lgdi32 -luser32 -lshell32 -luuid -lpsapi -ladvapi32 -lws2_32 -lwinhttp -lbcrypt
makensis -V2 installer/hindcut.nsi
