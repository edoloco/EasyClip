#!/usr/bin/env bash
# Compila dist/EasyClip.exe (Windows 10/11 de 64 bits) desde Linux, WSL o MSYS2.
# En Debian/Ubuntu/WSL: sudo apt install g++-mingw-w64-x86-64 librsvg2-bin imagemagick
set -euo pipefail
cd "$(dirname "$0")"
P=x86_64-w64-mingw32
CXX=$P-g++; command -v $P-g++-posix >/dev/null && CXX=$P-g++-posix   # std::thread necesita la variante posix
mkdir -p build dist

# Icono y logo a partir de los SVG
for t in 16 24; do rsvg-convert -w $t assets/logo-chico.svg -o build/i$t.png; done
for t in 32 48 64 128 256; do rsvg-convert -w $t assets/logo.svg -o build/i$t.png; done
convert build/i{16,24,32,48,64,128,256}.png build/easyclip.ico
cp build/i256.png build/logo.png

# Aplicación
$P-windres -Isrc -Ibuild src/easyclip.rc -O coff -o build/recursos.o
$CXX -std=c++17 -O3 -Wall -Wextra -municode -mwindows -static -s \
    -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -Isrc \
    src/main.cpp src/grabador.cpp src/selector.cpp build/recursos.o \
    -lgdiplus -lcomctl32 -lshlwapi -lole32 -luuid -lksguid -lmfuuid -lmsimg32 -lwinmm -o dist/EasyClip.exe
ls -l dist/EasyClip.exe
