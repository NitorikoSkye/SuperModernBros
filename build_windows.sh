#!/bin/bash
# Cross-compiles SuperMarioBros.exe for Windows with MinGW-w64. Needs SDL2 (mingw dev build) in $SDL_PREFIX.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++-posix}
RES=${RES:-x86_64-w64-mingw32-windres}
SDL_PREFIX=${SDL_PREFIX:-/usr/x86_64-w64-mingw32}
BOOST_INC=${BOOST_INC:-/usr/include/boost}   # header-only Boost (property_tree, utility/binary)
mkdir -p out/inc && ln -sfn "$BOOST_INC" out/inc/boost
FL="-std=c++17 -O2 -isystem out/inc -I src -I third -isystem third/inc -I $SDL_PREFIX/include -I $SDL_PREFIX/include/SDL2"
mkdir -p out/obj
$RES -I assets -i assets/icon.rc -O coff -o out/icon.res.o
for f in src/*.cpp src/Emulation/*.cpp src/SMB/*.cpp src/Util/*.cpp; do
  $CXX $FL -c $f -o out/obj/$(echo $f | tr / _).o &
done
wait
$CXX -static -mwindows out/obj/*.o out/icon.res.o -o out/SuperModernBros.exe -L $SDL_PREFIX/lib -lmingw32 -lSDL2main -lSDL2 \
  -lcomdlg32 -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32 -lsetupapi -lshell32 -ldinput8 -s
ls -la out/SuperModernBros.exe
