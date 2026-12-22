# Building the toolkit

You build the toolkit on top of a game folder that XCX Recomp's own setup made: the setup builds the game from your
files, and this build replaces its program with one that has the toolkit. XCX Recomp's
[building.md](../../docs/building.md) has the full details; this page is the short path.

> [!WARNING]
> **Back up `<game folder>/profile` before installing.** It holds your saves, and a build that goes wrong can damage
> them. Installing keeps the program it replaces as `xcx.release` (Linux) or `xcx.exe.release` (Windows): rename it
> back to undo, and the next setup run restores the rest.

The toolkit's hooks are for game version 2.0.0 only.

## Linux

Tried on Linux Mint 22.3 with an NVIDIA graphics card.

You need:

- A game folder made by XCX-Setup for Linux, and the unpacked XCX-Setup release folder.
- git, Ninja, and the system's C++ library headers. On Linux Mint or Ubuntu:

  ```sh
  sudo apt install git ninja-build libstdc++-13-dev
  ```

- Newer SDL and Vulkan headers than most distributions ship: unpack
  [SDL 3.4.18](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.18) and
  [Vulkan-Headers vulkan-sdk-1.4.341.0](https://github.com/KhronosGroup/Vulkan-Headers/releases/tag/vulkan-sdk-1.4.341.0)
  anywhere. Only their `include` folders are used.

Then:

```sh
git clone https://github.com/Sputnix1/xcxde-recomp-cinematic-toolkit
cd xcxde-recomp-cinematic-toolkit
XCX_SDL3_INCLUDE=<SDL3-3.4.18>/include XCX_VULKAN_INCLUDE=<Vulkan-Headers>/include \
    sh cinematic/tools/build-linux.sh <XCX-Setup folder> <game folder>
```

The first build takes a few minutes; later ones only rebuild what changed. Start the game as usual and press F3 in the
open world.

**DLSS.** The Linux setup does not download NVIDIA's DLSS library, so DLSS falls back to the game's own scaling and
the settings menu says "not running (library missing?)" under Upscaler. Take `libnvidia-ngx-dlss.so.310.9.1` from
`lib/Linux_x86_64/rel` of [NVIDIA's DLSS repository](https://github.com/NVIDIA/DLSS/tree/v310.9.1/lib/Linux_x86_64/rel)
(under NVIDIA's licence) and put it in the game folder.

## Windows

Not yet tried: see [windows-checklist.md](windows-checklist.md).

You need a game folder made by XCX-Setup for Windows, the unpacked XCX-Setup release folder, and git. In PowerShell:

```powershell
git clone https://github.com/Sputnix1/xcxde-recomp-cinematic-toolkit
cd xcxde-recomp-cinematic-toolkit
<XCX-Setup>\python\python.exe tools\dev_build.py --setup <XCX-Setup> --game <game folder> --install
```

This is XCX Recomp's own command for a dev build: it compiles with the release's toolchain and copies the program into
the game folder. Close the game first: while it runs, the build stops before copying anything.

## Checking a build

The toolkit's own tests run without the game:

```sh
python cinematic/tests/hooks_listed_test.py
python cinematic/tests/freecam_fly_test.py
python cinematic/tests/freecam_seq_test.py
python cinematic/tests/freecam_win_test.py
```

The last three need clang. `tools/ci_tests.py` runs them along with XCX Recomp's own tests. Scripted runs in the game
are in `cinematic/tools/plans/`; each file's first lines say how to run it.
