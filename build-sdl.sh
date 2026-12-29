#!/bin/bash
# Build the SDL2 / OpenGL edition (apps/sdl): the Windows .exe (cross-compiled with MinGW-w64), or a native build on this
# machine for testing.
#
#   ./build-sdl.sh            native build: build/sdl/OpenRiseOfNations (needs SDL2: brew install sdl2 / apt install libsdl2-dev)
#   ./build-sdl.sh windows    build/windows/OpenRiseOfNations.exe + SDL2.dll (needs x86_64-w64-mingw32-g++ and
#                             WIN_DEPS=<dir> holding zlib-1.3.1/libz.a and SDL2-<ver>/x86_64-w64-mingw32; see docs/windows.md)
set -euo pipefail
cd "$(dirname "$0")"

TARGET="${1:-native}"
SRCS_APP=(apps/sdl/*.cpp apps/shared/*.cpp platform/common/*.cpp platform/gl/*.cpp platform/sdl/*.cpp)
INC=(-I engine -I platform/gl -I platform/common -I platform/audio -I apps/sdl -I apps/shared -I third_party)
# -ffp-contract=off: no fused multiply-add, so the simulation computes bit for bit what the Mac build computes.
CXXFLAGS=(-std=c++17 -O2 -ffp-contract=off -Wall -Wno-unused-parameter -Wno-sign-compare)
# This build's version (VERSION), for the update check (apps/shared/updater.cpp).
CXXFLAGS+=("-DRON_VERSION=\"$(cat VERSION 2>/dev/null || echo 0.0.0)\"")

if [[ "$TARGET" == "windows" ]]; then
	CXX=x86_64-w64-mingw32-g++
	DEPS="${WIN_DEPS:-../deps-win}"
	SDL_DIR=$(ls -d "$DEPS"/SDL2-*/x86_64-w64-mingw32 | head -1)
	ZLIB_DIR="$DEPS/zlib-1.3.1"
	OUT=build/windows
	mkdir -p "$OUT/obj"
	FLAGS=("${CXXFLAGS[@]}" "${INC[@]}" -I "$SDL_DIR/include/SDL2" -I "$ZLIB_DIR")
	LIBS=(-L "$SDL_DIR/lib" -lmingw32 -lSDL2main -lSDL2 -L "$ZLIB_DIR" -lz -lopengl32 -lws2_32 -liphlpapi -lshell32 -lole32
	      -static-libgcc -static-libstdc++ -Wl,-Bstatic -lstdc++ -lwinpthread -Wl,-Bdynamic -mwindows)
	EXE="$OUT/OpenRiseOfNations.exe"
else
	CXX=clang++
	command -v "$CXX" >/dev/null || CXX=g++
	SDL_CFLAGS=$(sdl2-config --cflags)
	SDL_LIBS=$(sdl2-config --libs)
	OUT=build/sdl
	mkdir -p "$OUT/obj"
	FLAGS=("${CXXFLAGS[@]}" "${INC[@]}" $SDL_CFLAGS)
	LIBS=($SDL_LIBS -lz)
	if [[ "$(uname)" == "Darwin" ]]; then LIBS+=(-framework OpenGL); else LIBS+=(-lGL -lpthread); fi
	EXE="$OUT/OpenRiseOfNations"
fi

echo "Compiling with $CXX ($TARGET)..."
OBJS=()
pids=()
for src in engine/*/*.cpp "${SRCS_APP[@]}"; do
	obj="$OUT/obj/$(echo "$src" | tr '/' '_' | sed 's/\.cpp$/.o/')"
	OBJS+=("$obj")
	if [[ ! -f "$obj" || "$src" -nt "$obj" || ( "$src" == apps/shared/updater.cpp && VERSION -nt "$obj" ) || -n "$(find "$(dirname "$src")" engine platform/gl platform/common platform/audio apps/sdl apps/shared -name '*.hpp' -newer "$obj" 2>/dev/null | head -1)" ]]; then
		"$CXX" "${FLAGS[@]}" -c "$src" -o "$obj" &
		pids+=($!)
		if (( ${#pids[@]} >= 8 )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
	fi
done
for p in ${pids[@]+"${pids[@]}"}; do wait "$p" || exit 1; done

echo "Linking $EXE..."
"$CXX" "${OBJS[@]}" "${LIBS[@]}" -o "$EXE"

if [[ "$TARGET" == "windows" ]]; then
	cp recomplauncher.json "$OUT/"
	cp "$SDL_DIR/bin/SDL2.dll" "$OUT/"
	mkdir -p "$OUT/resources"
	cp apps/map-mac/resources/menu-logo.png "$OUT/resources/" 2>/dev/null || true
	echo "Done: $OUT (copy the whole folder to the Windows PC)"
else
	mkdir -p "$OUT/resources"
	cp apps/map-mac/resources/menu-logo.png "$OUT/resources/" 2>/dev/null || true
	echo "Done: $EXE"
fi
