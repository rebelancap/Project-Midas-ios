![Project Midas](port/include/presskit/PM%20thin%201%20-%20full.png)

# Project Midas

This is a video game about Jimothy's presumed-dead best friend Jarvis turns out to be alive, and in possession of a space laser he intends to point at a city - so Jimothy goes to the Cuban jungle and drops Jarvis off a satellite dish.

Project Midas is a work-in-progress PC port of GE, built from the N64 decompilation. It runs on Windows and Linux and reads its game data from your own copy of the US cart.

## AI Disclaimer

Claude was used in the making of this project. If you don't agree with this, please do not download either the executables or the source.

## Playing

1. Put your GE (USA) cart image in the `Data` folder next to the executable. See `Data/README.txt` for the accepted formats and other ways to point the game at it.
2. Run `ProjectMidas.exe` (Windows) or `ProjectMidas` (Linux).

Files next to the executable:

| Path | What it is |
| --- | --- |
| `midas.ini` | Settings. Written on first run; delete it to restore the defaults. See `midas_ini_help.txt`. |
| `Data/` | Your cart image goes here. |
| `Data/Saves/midas.sav` | Save file. An older `eeprom.bin` in that folder is imported once and kept. |
| `Data/Profiles/` | Player profiles (`.geprofile`) and lifetime multiplayer stats (`.gestats`). |
| `Data/WeaponSets/` | Custom multiplayer weapon sets (`.gewset`). |
| `Data/MatchSettings/` | Saved multiplayer settings (`.gemp`), from Load / Save Settings. |
| `Data/Devices/` | Per-device settings (`.gedevice`). Keyboard and mouse binds are in `kbm.gedevice`. |
| `gamecontrollerdb.txt` | SDL controller mappings. |
| `gamecontrollerdefault.txt` | Built-in controller layouts. |
| `gamecontrolleruser.txt` | Your saved controller layouts. |
| `Data/Logs/ge_direct.log` | The run log on Windows (the game opens no console window). |
| `Data/Logs/crash-<date>_<time>.log` | One report per crash: what happened, where the game was, the stack, system info and your settings. `crash-latest.txt` names the newest. See `docs/port/crash-reports.md`. |

An older `ge.ini` is renamed to `midas.ini` automatically on first run.

## iPhone, iPad and Apple Vision Pro

The iOS and visionOS builds of this fork install through SideStore / AltStore (see `.github/README.md`). On first launch the app asks for your own GE (USA) cart image; nothing of the game is in the app.

### Texture packs

Without your own copy of GoldenEye XBLA, the way to HD textures is a community pack. **GoldenEye 007 HD** (by intermissionfb and GhostlyDark: level surfaces, effects, weapons, HD fonts) works as it is.

**iPhone / iPad**

1. Open <https://github.com/GhostlyDark/GoldenEye-007-HD>, tap **Code → Download ZIP**. The pack has no releases; the repository zip (`GoldenEye-007-HD-master.zip`, about 2.4 GB) is the download. Do it on Wi-Fi.
2. In **Files**, move the zip to **On My iPhone → Project Midas → texturepacks**.
3. **Tap the zip.** Files unzips it into a folder, `GoldenEye-007-HD-master`: that folder is the pack. Delete the zip afterwards to get its 2.4 GB back (the folder needs about 2.2 GB).
4. In the game: **gear → Settings → Textures → Texture pack**, pick `GoldenEye-007-HD-master`. It applies immediately. A zip that has not been unzipped is not listed.

**Apple Vision Pro:** the same, in the Files app (On My Apple Vision Pro → Project Midas → texturepacks).

**HD text only:** the pack's fonts are one small folder, `GOLDENEYE/UI/Letters` inside `GoldenEye-007-HD-master` (208 pictures, about 1 MB: both game fonts, every menu, briefing, watch and pickup message). Copy just that `Letters` folder into `texturepacks` (it can be renamed, for example `HD text`), delete the rest, and pick it under **Texture pack**: the text is HD everywhere and every other surface stays N64. You still need the zip once to get the folder out of it; unzipping it on a computer and sending the folder over (AirDrop, Files) saves the 2.4 GB on the device.

What to expect:

- Pictures larger than 2048 pixels on a side are read at half size (or smaller) on iPhone, iPad and Vision Pro to save memory; most of the pack is 1024 to 2048 and is shown as made. `[video] TexPackMaxDim` in `midas.ini` sets the limit (`0` = none).
- Pack pictures are read from storage in the background: a surface may show its original N64 texture for a moment the first time it appears, then switch to the pack's picture. The game does not pause for it.
- With the GoldenEye XBLA graphics also on, levels the remaster redrew use the remaster's art and the pack covers the rest. Turn XBLA off to see the pack everywhere.
- The pack is a work in progress by its authors; some surfaces stay N64.
- Packs made for GLideN64 or Rice (`GOLDENEYE#<checksum>#...png`) and Perfect Dark-style numbered packs (`0a9a.png`) are both read, in folders of any depth. `.hts`/`.htc` caches are not: use the PNG download.

## Building

The build runs in Docker, which has every tool and library both builds need. You also need the GE (USA) cart as `baserom.u.z64` in the repository root:

```
sha1: abe01e4aeb033b6c0836819f549c791b26cfde83
```

### On Windows: use WSL

The commands below are for a Linux shell. On Windows, run them in WSL:

1. Install WSL with Ubuntu (`wsl --install` in PowerShell), and turn on WSL integration in Docker Desktop (Settings > Resources > WSL integration).
2. Open the Ubuntu terminal and clone the repository inside WSL, not under `/mnt/c` (much faster):
   ```
   cd ~
   git clone https://github.com/murkantor/Project-Midas.git
   cd Project-Midas
   ```
3. Copy your cart in, for example from your Windows Downloads folder:
   ```
   cp /mnt/c/Users/<you>/Downloads/baserom.u.z64 .
   ```

### Build steps

1. Build the image (once):
   ```
   docker build --network=host --build-arg HOST_UID=$(id -u) --build-arg HOST_GID=$(id -g) -t goldeneye .
   ```
2. Start a container in the repository:
   ```
   docker run --rm -it -v $(pwd):/home/dev/project goldeneye
   ```
3. Extract the assets (once):
   ```
   ./scripts/extract_baserom.u.sh
   make convert_props convert_chrs convert_guns combine_images
   ```
4. Build for Windows (x64):
   ```
   cmake -B build_win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-x86_64.cmake -DCMAKE_BUILD_TYPE=Debug -DGE_VIDEO=ON -DSDL3_MINGW_ROOT=$HOME/sdl3-mingw/SDL3-3.4.18/x86_64-w64-mingw32
   cmake --build build_win -j$(nproc)
   ```
5. Build for Linux (x86_64):
   ```
   cmake -B build_pc -DCMAKE_BUILD_TYPE=Debug -DGE_VIDEO=ON -DSDL3_LINUX_ROOT=$HOME/sdl3-linux-x86_64
   cmake --build build_pc -j$(nproc)
   ```

| Build | Game | Next to it |
| --- | --- | --- |
| Windows | `build_win/ProjectMidas.exe` | `SDL3.dll`, the controller files, `Data/` |
| Linux | `build_pc/ProjectMidas` | `libSDL3.so.0`, the controller files, `Data/` |

To play, put a copy of `baserom.u.z64` in that build's `Data/` folder, or start the game without one and pick the file in the window that opens (the game remembers where it is). On Windows, copy the whole `build_win` folder somewhere in Windows (from WSL: `explorer.exe build_win`) and run `ProjectMidas.exe` there. The Linux build needs SDL3 and OpenGL on the machine that runs it. Ubuntu 24.04 and Debian 12 have no `libsdl3` package, so use the bundled one: the build copies `libSDL3.so.0` next to `ProjectMidas` and the exe finds it there (`RUNPATH $ORIGIN`), as the release's `linux` folder does. Keep the two files together. OpenGL comes from the distro (`libgl1` on Ubuntu). The bundled SDL runs on X11 and Wayland; on Wayland the game switches to X11 (XWayland) by itself when split-screen players have their own mouse or keyboard, or Player Windows is on, because Wayland merges every mouse into one pointer and cannot place windows. `[display] video_driver=` in `midas.ini` overrides that choice.

### 32-bit builds

The game is a 64-bit process whose data is pinned below 2 GB (`docs/port/sdl3-x64-migration.md`, section 1). The old 32-bit build is kept behind `GE_32BIT` so the two can be compared: `cmake/mingw-i686.cmake` turns it on for Windows, and `-DGE_32BIT=ON` does on Linux, where it needs a 32-bit SDL3 (`SDL3_LINUX_ROOT` pointing at an `-m32` build of the step above) and the i386 multiarch libraries the Docker image no longer installs. `GE_ROMDATA_FALLBACK=ON` only works with `GE_32BIT=ON`: the compiled-in assets assume 4-byte pointers.
```
cmake -B build_win32 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Debug -DGE_VIDEO=ON -DSDL3_MINGW_ROOT=$HOME/sdl3-mingw/SDL3-3.4.18/i686-w64-mingw32
cmake --build build_win32 -j$(nproc)
```

## Known issues

- On some Linux systems, levels draw as a few large blank triangles. Starting the game with these environment variables works around it:
  ```
  GE_FULLHEIGHT=0 GE_EDGEINSET=1 ./ProjectMidas
  ```

## More

- `docs/port/` has design notes for the port.
- `docs/port/linux-build-notes.md` covers Linux-specific details.

## Contributing

Netplay is already in progress. Please contribute here rather than forking; see [CONTRIBUTING.md](CONTRIBUTING.md) for what a good pull request looks like, including the rules for AI-assisted changes.

## Made with Claude

Project Midas is developed by Murkantor with the help of Claude, Anthropic's AI model. Claude writes much of the port's code and documentation and investigates bugs, under Murkantor's direction. Murkantor sets the goals, reviews the changes, and plays and tests every build.

## License

The Project Midas port code is MIT licensed; see [LICENSE](LICENSE). The license does not cover the decompiled game code, GE itself or its assets. Bundled third-party code keeps its own license; see `tools/THIRD_PARTY_NOTICES.txt`.

## Acknowledgements

Project Midas builds on the work of many people and projects.

### Projects and references

- [GoldenEye decompilation](https://github.com/n64decomp/007) by KholdFuzion and contributors
- [GoldenEye docs](https://github.com/kholdfuzion/goldeneye_docs) by KholdFuzion and contributors
- [Perfect Dark decompilation](https://github.com/n64decomp/perfect_dark) by Ryan Dwyer and contributors
- [Perfect Dark PC port](https://github.com/fgsfdsfgs/perfect_dark) by fgsfds and contributors
- [GE Plus](https://github.com/Joshua-1248/GoldenEye-007-Plus) by Joshua
- Fast3D renderer by Emill and MaikelChan (MIT)
- [SDL3](https://github.com/libsdl-org/SDL) and [glad](https://github.com/Dav1dde/glad)
- [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB)
- [ido-static-recomp](https://github.com/decompals/ido-static-recomp), [rabbitizer](https://github.com/Decompollaboration/rabbitizer), [qemu-irix](https://github.com/n64decomp/qemu-irix) and [armips](https://github.com/Kingcom/armips)
- The 1964 emulator and its GE/Perfect Dark mouse injector
- [pj64raphnetraw](https://github.com/raphnet/pj64raphnetraw) by Raphael Assenat ([raphnet-tech](https://www.raphnet-tech.com)), the reference for the raphnet adapter protocol

### Bundled third-party code

Each keeps its own license. The full license texts are in [`tools/THIRD_PARTY_NOTICES.txt`](tools/THIRD_PARTY_NOTICES.txt).

- [Fast3D renderer](https://github.com/Emill/n64-fast3d-engine) by Emill and MaikelChan (MIT), in `port/fast3d`
- [glad](https://github.com/Dav1dde/glad) by David Herberth, with the Khronos platform header by The Khronos Group (MIT-style), in `port/fast3d/glad`
- [SDL3](https://github.com/libsdl-org/SDL) by Sam Lantinga and contributors (zlib), linked at runtime
- [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) by Gabriel Jacobo and contributors (zlib), in `tools/gamecontrollerdb.txt`
- [SpectNetIDE](https://github.com/Dotneteer/spectnetide) by Istvan Novak (MIT), Z80 opcode comments in `src/game/spectrum_hw.h`
- [inflate.c](https://www.gnu.org/software/gzip/) by Mark Adler (public domain), in `src/inflate` and `src/game/zlib.c`
- [gzip 1.2.4](https://www.gnu.org/software/gzip/) by Jean-loup Gailly (GPL-2.0+), build tool in `tools/gzipsrc`
- [stb_truetype](https://github.com/nothings/stb) by Sean Barrett (public domain), in `port/external/stb`
- [puff](https://github.com/madler/zlib/tree/develop/contrib/puff) by Mark Adler (zlib), build tool in `tools/extractor`
- [armips](https://github.com/Kingcom/armips) by Kingcom (MIT), build tool in `tools/armips.cpp`
- [rabbitizer](https://github.com/Decompollaborate/rabbitizer) by Decompollaborate (MIT), build tool in `tools/ido5.3_recomp/rabbitizer`
- [ido-static-recomp](https://github.com/decompals/ido-static-recomp) by Emill and decompals (no license published), build tool in `tools/ido5.3_recomp`

GE is owned by Rare, Nintendo and the Bond rights holders. This project contains no game assets.
