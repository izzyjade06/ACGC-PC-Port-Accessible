# Animal Crossing PC Port

A native PC port of Animal Crossing (GameCube) built on top of the [ac-decomp](https://github.com/ACreTeam/ac-decomp) decompilation project.

The game's original C code runs natively on x86, with a custom translation layer replacing the GameCube's GX graphics API with OpenGL 3.3.

This repository does not contain any game assets or assembly whatsoever. An existing copy of the game is required.

Supported versions: GAFE01_00: Rev 0 (USA)

**Blind and low-vision players:** this port is built to be fully playable with a screen reader (NVDA, JAWS,
or Windows voices; Speech Dispatcher on Linux), with sound cues, an object tracker, auto-walk and optional 3D
headphone audio. See [ACCESSIBILITY.md](ACCESSIBILITY.md). So far it has been tested with automated
playthroughs, not yet a full playthrough by a blind player, so reports of anything that doesn't speak or
can't be reached are very welcome.

## Quick Start (Pre-built Release)

Pre-built releases are available on the [Releases](https://github.com/flyngmt/ACGC-PC-Port/releases) page. No build tools required.

1. Download and extract the latest release zip
2. Place your disc image in the `rom/` folder
3. Run `AnimalCrossing.exe`

The game reads all assets directly from the disc image at startup. No extraction or preprocessing step is needed.
If no usable disc image is found, the game opens a file window to choose yours: it checks that the file is
Animal Crossing (USA), revision 0, says what is wrong if not, and copies it into `rom/`. Other disc images in
`rom/` are skipped. `--import-disc FILE` does the same without a window.

## Building from Source

Only needed if you want to modify the code. Otherwise, use the [pre-built release](https://github.com/flyngmt/ACGC-PC-Port/releases) above.

### Requirements

- **MSYS2** (https://www.msys2.org/)
- **Animal Crossing (USA) disc image** (ISO, GCM, or CISO format)

### MSYS2 Packages

Open **MSYS2 MINGW32** from your Start menu and install:

```bash
pacman -S mingw-w64-i686-gcc mingw-w64-i686-cmake mingw-w64-i686-SDL2 mingw-w64-i686-ninja
```

(`mingw-w64-i686-make` is no longer in the MSYS2 repositories; `build_pc.sh` uses Ninja when
`mingw32-make` is not installed.)

### Build Steps

1. Clone the repository:
   ```bash
   git clone https://github.com/flyngmt/ACGC-PC-Port.git
   cd ACGC-PC-Port
   ```

2. Build (from **MSYS2 MINGW32** shell):
   ```bash
   ./build_pc.sh
   ```

3. Place your disc image in the `rom/` folder:
   ```
   pc/build32/bin/rom/YourGame.ciso
   ```

4. Run:
   ```bash
   pc/build32/bin/AnimalCrossing.exe
   ```

## Building on Linux

The Linux version is a native 32-bit (i686) build of the same code, like the Windows one, for 64-bit x86
distributions with 32-bit libraries enabled.

### With Docker (nothing else to install)

```bash
pc/tools/linux/docker_build.sh
```

This builds the `acgc-linux32-build` image from `pc/tools/linux/Dockerfile` (Debian 12, GCC in 32-bit mode,
SDL2 2.32 built from source) and puts the game in `pc/build-linux32/bin/`. It runs from Linux, macOS, or Git Bash
on Windows with Docker Desktop, on an x86-64 machine (the image is `linux/amd64`; arm64 machines such as Apple
silicon Macs are not supported); `--clean` forces a full rebuild. A rebuild replaces only the program files in
`bin/`: your `rom/`, `save/` and settings stay as they are, also when `rom/` or `save/` is a symlink. GitHub
Actions builds the same way
(`.github/workflows/linux-build.yml`), with `libphonon.so` for 3D audio, and uploads the game as
`AnimalCrossing-linux-i686.tar.gz` (a tarball, so `AnimalCrossing` stays executable). Use this route for builds
you give to other people: its SDL2 loads X11, Wayland, PulseAudio, PipeWire and ALSA only when they are present.

### Native build

On 64-bit Debian or Ubuntu:

```bash
sudo dpkg --add-architecture i386
sudo apt update
sudo apt install gcc-multilib g++-multilib cmake ninja-build libsdl2-dev:i386 libgl-dev:i386
./build_pc_linux.sh
```

On Fedora (not tested): `sudo dnf install gcc gcc-c++ glibc-devel.i686 libstdc++-devel.i686
libstdc++-static.i686 cmake ninja-build SDL2-devel.i686 mesa-libGL-devel.i686`, then `./build_pc_linux.sh`.

`build_pc_linux.sh` configures CMake with `pc/cmake/Toolchain-linux32.cmake` (GCC with `-m32`, or
`i686-linux-gnu-gcc` when it is installed) and builds into `pc/build-linux32/`. It bundles your distribution's
32-bit SDL2.

For the optional 3D audio, run `pc/tools/fetch_steamaudio.sh` once before building. It builds the 32-bit
Linux Steam Audio library, `libphonon.so`, from source in Docker for any processor with SSE2: Valve's prebuilt
one (`--prebuilt`) only runs on processors with AVX-512, and elsewhere the game would report 3D audio as
unavailable and keep stereo.

### Running

1. Place your disc image in `pc/build-linux32/bin/rom/`, or let the game ask for it on first start (the file
   window uses zenity or kdialog, both read by Orca).
2. Run `pc/build-linux32/bin/AnimalCrossing`, or open it from your file manager: when it is started from
   another folder without `rom/` or `shaders/`, it switches to its own folder.

`bin/` carries its own libraries and finds them next to the executable: SDL2, Prism for speech (with the
Speech Dispatcher client it needs) and, if fetched, Steam Audio. The C++ runtime is linked in. Players need:

- 64-bit x86 Linux with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 or later).
- 32-bit OpenGL 3.3 drivers and the 32-bit sound client library. Debian/Ubuntu:
  ```bash
  sudo dpkg --add-architecture i386
  sudo apt update
  sudo apt install libgl1:i386 libgl1-mesa-dri:i386 libpulse0:i386
  ```
  With NVIDIA's driver, also install its 32-bit GL package (for example `libnvidia-gl-550:i386`).
  Fedora: `mesa-dri-drivers.i686 mesa-libGL.i686 pulseaudio-libs.i686`. Arch: `lib32-mesa lib32-libpulse`.
  Do not count on Steam for them: Steam from Flatpak or Snap installs none of these on the system (its 32-bit
  libraries stay inside its sandbox). If one is missing, the game says which (spoken, and printed in the
  terminal) and closes.
- For speech: Speech Dispatcher (the `speech-dispatcher` package, included with most desktops; the game starts
  it when it is not running). Orca is optional; see [ACCESSIBILITY.md](ACCESSIBILITY.md#linux).

## Controls

Keyboard bindings are customizable via `keybindings.ini` (next to the executable). Mouse buttons (Mouse1/Mouse2/Mouse3) can also be assigned.

### Keyboard (defaults)

| Key | Action |
|-----|--------|
| WASD | Move (left stick) |
| Arrow Keys | Camera (C-stick) |
| Space | A button |
| Left Shift | B button |
| Enter | Start |
| X | X button |
| Y | Y button |
| Q / E | L / R triggers |
| Z | Z trigger |
| I / J / K / L | D-pad (up/left/down/right) |

### Gamepad

SDL2 game controllers are supported with automatic hotplug detection. Button mapping follows the standard GameCube layout.

## Command Line Options

| Flag | Description |
|------|-------------|
| `--verbose` | Enable diagnostic logging |
| `--no-framelimit` | Disable frame limiter (unlocked FPS) |
| `--model-viewer [index]` | Launch debug model viewer (structures, NPCs, fish) |
| `--time HOUR` | Override in-game hour (0-23) |

## Settings

Graphics settings are stored in `settings.ini` and can be edited manually or through the in-game options menu:

- Resolution (up to 4K)
- Fullscreen toggle
- VSync
- MSAA (anti-aliasing)
- Texture Loading/Caching (No need to enable if you aren't using a texture pack)

## Texture Packs

Custom textures can be placed in `texture_pack/`. Dolphin-compatible format (XXHash64, DDS).

I highly recommend the following texture pack from the talented artists of Animal Crossing community.

[HD Texture Pack](https://forums.dolphin-emu.org/Thread-animal-crossing-hd-texture-pack-version-23-feb-22nd-2026)

## Save Data

Save files are stored in `save/` using the standard GCI format, compatible with Dolphin emulator saves. Place a Dolphin GCI export in the save directory to import an existing save.

## Credits

This project would not be possible without the work of the [ACreTeam](https://github.com/ACreTeam) decompilation team. Their complete C decompilation of Animal Crossing is the foundation this port is built on.

## AI Notice

AI tools such as Claude were used in this project. The accessibility layer (`pc/src/pc_access_*` and
`docs/accessibility/`) was written primarily by Claude Code, directed and tested by izzyjade06.

## FAQ

See [FAQ](FAQ.md) for more info.
