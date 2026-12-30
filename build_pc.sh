#!/bin/bash
# PC preview (interface, addons, torrents; no video). Needs headers in build/host/include, see README.
set -e; cd "$(dirname "$0")"; O=build/host; mkdir -p $O
F="-std=c++17 -O1 -g -Wall -Wextra -DNO_MPV $PC_FLAGS -I$O/include -I$O/include/freetype2 $(pkg-config --cflags sdl2)"; pids=()
for f in src/core/*.cpp src/torrent/*.cpp src/media/*.cpp src/app/*.cpp; do o=$O/$(basename $f .cpp).o; if [ ! -e $o ] || [ -n "$(find src -newer $o \( -name '*.hpp' -o -path "$f" \) -print -quit)" ]; then g++ $F -c $f -o $o & pids+=($!); fi; done
for p in "${pids[@]}"; do wait $p; done
L=/usr/lib/x86_64-linux-gnu; g++ $PC_FLAGS $O/{json,http,stremio,torrent,blocks,usenet,archive,session,gfx,player,app,browse,manage,main,platform_pc}.o $(pkg-config --libs sdl2 libcurl libjpeg libpng) $L/libfreetype.so.6 $L/libwebp.so.7 $L/libarchive.so.13 -lz -lGLESv2 -pthread -o $O/foyerlight
