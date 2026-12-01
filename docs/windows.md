# OpenRiseOfNations on Windows (SDL2 + OpenGL)

The Windows build is the same engine as the macOS app with a portable front end: SDL2 for the window, input and sound,
OpenGL 3.3 for the renderer (`platform/gl`: the same `ron::gfx` API as the Metal backend, same render states, combiner,
HDR tonemap and bloom), and `apps/sdl/main.cpp` (the SDL shell). The menu, game view, HUD and scenario scripts are the
code the Mac app runs too (`apps/shared`, `platform/common`). It also builds and runs on
macOS and Linux, which is how it is tested side by side with the Metal app.

## Playing

1. Own *Rise of Nations: Extended Edition* (Steam). The game must be installed: OpenRiseOfNations reads its files.
2. Unzip `OpenRiseOfNations-windows.zip` anywhere and run `OpenRiseOfNations.exe` (keep `SDL2.dll` and `resources\`
   next to it).
3. The game folder is found in the usual Steam libraries; otherwise the app asks for it once and remembers it
   (`Change…` on the Main Menu picks another one). Settings live in `%APPDATA%\OpenRiseOfNations`.

Requirements: 64-bit Windows 10 or 11, a GPU with OpenGL 3.3.

## LAN multiplayer (Windows and Mac together)

Every player runs OpenRiseOfNations (Windows `.exe` or the macOS app, same version) with the same game files.

- **Host**: Main Menu → Multiplayer → Host, pick a skirmish map, Play. A window shows your address and who has joined;
  Start opens the skirmish setup (who plays each nation, nation, team, difficulty), Start again launches the game.
- **Join**: Main Menu → Multiplayer → Join, type the host's address.
- Allow the app through the firewall when Windows / macOS asks (TCP port 47624).

The game runs in deterministic lockstep: every computer simulates everything and only player commands travel over the
network. The title bar shows `LAN: waiting for players…` while a computer catches up and `DESYNC` if two simulations
ever disagree (please report it with the map and what happened). Both builds compile the simulation with
`-ffp-contract=off` so that ARM Macs and x86 PCs compute bit-identical results.

This plays with other OpenRiseOfNations players only, not with the original game.

## Building

Cross-compiling from macOS or Linux:

```bash
# MinGW-w64 (brew install mingw-w64 / apt install mingw-w64), then the SDL2 MinGW SDK and zlib:
mkdir -p ../deps-win && cd ../deps-win
curl -sLO https://github.com/libsdl-org/SDL/releases/download/release-2.30.9/SDL2-devel-2.30.9-mingw.tar.gz
tar xzf SDL2-devel-2.30.9-mingw.tar.gz
curl -sLO https://zlib.net/fossils/zlib-1.3.1.tar.gz && tar xzf zlib-1.3.1.tar.gz
make -C zlib-1.3.1 -f win32/Makefile.gcc PREFIX=x86_64-w64-mingw32- libz.a
cd - && WIN_DEPS=../deps-win ./build-sdl.sh windows     # -> build/windows/OpenRiseOfNations.exe + SDL2.dll
```

Native SDL build (macOS / Linux, for testing): `./build-sdl.sh` → `build/sdl/OpenRiseOfNations`.

The `Windows build` GitHub Actions workflow does the cross-compile on every push and uploads the zip as an artifact.

## Status

The SDL build renders the same frames as the Metal app (terrain, water, trees, buildings, units, fog, HUD, minimap,
menus) and plays the same games. Differences: the folder picker and message boxes are native SDL / Windows dialogs;
trackpad pinch maps to SDL multi-gestures.
