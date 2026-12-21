# FreeFT: retail Fallout Tactics 1.27 port [![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)

## What this is

This repository ([github.com/PeterDowdy/FreeFT](https://github.com/PeterDowdy/FreeFT)) is a fork
of [FreeFT](https://github.com/nadult/FreeFT), the open-source isometric engine that Krzysztof
Jakubowski wrote, inspired by Fallout Tactics (Micro Forte, 2001).

The fork changes FreeFT from a game of its own into a **retail-exact port of Fallout Tactics:
Brotherhood of Steel, version 1.27**:

* It runs on **your own retail game data**. The `convert` tool turns an installed copy of Fallout
  Tactics into FreeFT data. No retail art, sound, maps or text is in this repository.
* It plays the retail single-player campaign (tutorials, core missions, bunkers, world map,
  random and special encounters, recruits, barter, endings) and the retail multiplayer modes, on
  the retail screens and with the retail rules.
* The rules come from the retail data files, the manual, measurements of the retail game and the
  retail executable (BOS.exe). Code comments give the BOS.exe address a rule comes from.
* **This branch, `retail-bugfix-1.0.0`, fixes the bugs that shipped in retail.** Everything
  else plays exactly like 1.27. Each fix, and each retail bug left as it is, is listed in
  [docs/retail-bugfixes.md](docs/retail-bugfixes.md); the full bug list is
  [docs/retail-bugs.md](docs/retail-bugs.md). Odd but deliberate retail design is kept. FreeFT
  features that retail does not have were removed.
* The known differences from retail are listed in
  [docs/retail-parity.md](docs/retail-parity.md).

## Branches and releases

| Branch | What it is |
|---|---|
| `retail-parity` | The retail-exact line. It behaves like 1.27, bugs included. Releases are tagged `retail-parity-vX.Y.Z`; the first is `retail-parity-v1.0.0`. |
| `retail-bugfix-1.0.0` | This branch: `retail-parity-v1.0.0` with retail's bugs fixed ([docs/retail-bugfixes.md](docs/retail-bugfixes.md)). Released as `retail-bugfix-v1.0.0`. |
| `main` | Starts at the same point as `retail-parity` and goes on with fixes for retail bugs, so it will differ from 1.27 where 1.27 is broken. |

Both lines are published. Tags from before this split were removed.

## Getting a build

Each release on the [releases page](https://github.com/PeterDowdy/FreeFT/releases) has
packages for three systems, built by GitHub Actions (see [docs/release.md](docs/release.md)):

| Package | System |
|---|---|
| `FreeFT-<version>-windows-x64.zip` | Windows 10 / 11, x64 |
| `FreeFT-<version>-linux-x64.tar.gz` | Linux x64 with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 or newer) |
| `FreeFT-<version>-macos-arm64.tar.gz` | macOS 13 or newer on Apple Silicon |

`SHA256SUMS` next to them has the checksums. A package holds the programs below, FreeFT's own
`data/` files, the docs and `README.txt` (requirements and first steps); it holds no Fallout
Tactics data. Unpack it, convert your retail data in the unpacked folder (see
[Converting the retail data](#converting-the-retail-data)) and run `freeft` there.

To run a package you need:

* **Fallout Tactics: Brotherhood of Steel, patched to 1.27** (the GOG and Steam versions are 1.27).
* A GPU and driver with **Vulkan 1.2** support. On Linux, the Vulkan loader (`libvulkan.so.1`)
  too. On macOS, Vulkan runs on Metal through MoltenVK, which is in the package.
* Linux: OpenSSL 3 (`libcrypto.so.3`, used by `convert`), X11 or Wayland.
* macOS: the programs are not signed by Apple; run `xattr -dr com.apple.quarantine .` in the
  unpacked folder once.
* Optional, at run time: `ffmpeg` on the `PATH`, to play the retail Bink (.bik) movies. Without it
  the movies are skipped.

Every push to the repository also builds the three packages; they are in the artifacts of the
push's `test` workflow run.

## Requirements for building

* Fallout Tactics 1.27, as above, to convert and run.
* Windows: Visual Studio 2022 with its LLVM / clang-cl toolset (MSVC itself is not supported,
  see the libfwk readme). Linux: gcc 12 or clang with C++20 support (CI uses Ubuntu 22.04 and
  gcc 12). macOS: Xcode (Apple clang), Apple Silicon.
* CMake 3.10 or newer, Ninja, Python 3 and a C++20 compiler.
* Linux: OpenSSL development files (`convert` links them).
* A Vulkan 1.2 GPU driver, as above. On macOS, `libMoltenVK.dylib` next to the executables (from
  a [MoltenVK release](https://github.com/KhronosGroup/MoltenVK/releases) or a package), or the
  Vulkan SDK.

## Getting the source

libfwk is a git submodule, and it has its own submodule (dear imgui). Clone recursively:

```
git clone --recursive https://github.com/PeterDowdy/FreeFT.git
```

For a clone made without `--recursive`, run `git submodule update --init --recursive`.

Everything comes from this fork's own repositories:

* `libfwk/` is [PeterDowdy/libfwk](https://github.com/PeterDowdy/libfwk) (branch `freeft`), a
  pinned copy of Krzysztof Jakubowski's [libfwk](https://github.com/nadult/libfwk).
* `libfwk/extern/imgui` is [PeterDowdy/extern_imgui](https://github.com/PeterDowdy/extern_imgui).
* Prebuilt dependency packages are downloaded from the releases of this repository
  (`windows-deps-1`, `linux-deps-1`, `macos-deps-1`: mpg123, libzip) and of the libfwk fork
  (`deps-windows-1`, `deps-linux-1`, `deps-macos-1`: SDL3, freetype, OpenAL Soft, ogg / vorbis,
  shaderc, Vulkan headers, zlib). See `dependencies.json` and `libfwk/dependencies.json`.

## Building

Run these from the repository root:

```
python3 libfwk/tools/configure.py download-deps        # prebuilt packages -> dependencies/
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
```

On Windows, configure through the script so that the clang-cl environment is set up:

```
python libfwk/tools/configure.py download-deps
python libfwk/tools/configure.py configure -T Release -G ninja-clang-cl
cmake --build build
```

On macOS (Apple Silicon) it is the same as on Linux. When the macOS packages cannot be
downloaded, build them (needs `pip install conan`; takes about half an hour):

```
conan profile detect
python3 libfwk/tools/configure.py build-deps
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
```

`configure.py configure` works on Linux and macOS too (`-G ninja`). Its default build type is
Debug. `configure.py build-deps` builds the packages locally with conan instead of downloading
them.

The executables are written to the **repository root**, not to `build/`. Debug builds get a `_dbg`
suffix and Develop builds a `_dev` suffix. The targets are:

| Target | What it is |
|---|---|
| `freeft` | The game |
| `convert` | Converts the retail game data into `data/` |
| `editor` | FreeFT's own map / tile editor (not the retail mission editor) |
| `freeft_tests` | Unit tests |
| `freeft_sp_test` | Single-player checks on the converted maps |
| `freeft_mp_stress` | Multiplayer server / client checks |
| `lobby_server` | FreeFT's server-list service for multiplayer |

`ninja -C build` with no target builds all of them.

## Converting the retail data

Run `convert` from the repository root. It writes into `./data/`:

```
./convert -p "<Fallout Tactics install folder>" all
```

On Linux with a Wine install the folder is, for example, `~/.wine/drive_c/<install folder>`.
On Windows, `convert.exe` with no arguments looks for the install itself and converts everything.

The `all` command takes a few minutes. It converts the files under `<install>/core` and inside its
`.bos` archives:

* `data/tiles`, `data/sprites`: tiles and sprites;
* `data/maps`: every campaign, tutorial, bunker, random / special encounter and multiplayer map
  (`.xml`, the retail entity layer in `.sp.xml`, Pip-Boy map images in `.pmap.zar`);
* `data/sounds`, `data/music`, `data/movies`, `data/locale`: sound, music, movies and text;
* `data/gui`: the retail screens, cursors, fonts and end-screen pictures;
* `data/campaign`: world-map cells and terrain from `bos.cam`;
* `data/keys.cfg`: the retail hotkey table.

The converted files are retail content: do not commit them. The data that is in the repository
(`data/tables.fods`, `data/perks.xml`, `data/mp_pool.xml`, `data/mp_maps.xml`,
`data/mission_media.xml`, `data/mission_minimaps.xml`, fonts and a few FreeFT files) is
FreeFT's own tables, generated from the retail data with the scripts in `tools/` and checked in.
The `data/maps/*.mod` files are FreeFT map patches, applied as a diff to the converted map of
the same name.

`convert` can also do one part at a time (`tiles`, `sprites`, `maps`, `sounds`, `campaign`),
with `-p` pointing at unpacked retail files and `-f <text>` to convert only matching files. Run
`./convert` with no command for the list.

## Running

Run `./freeft` from the repository root (or from an unpacked package) after converting. It
reads `data/` next to the executable and keeps its settings (`data/config.xml`) and saves
(`data/saves/`) there. It starts in its own folder, so it can be started from a file manager too;
the other programs must be run from their folder.

The game opens on the retail main menu. Controls, screens and rules are those of retail
Fallout Tactics, so the retail manual applies.

Command-line options:

* `-res <w> <h>`, `-pos <x> <y>`, `-fullscreen`: window size, position and full screen;
* `-nosound`, `-nomusic`;
* `-server <config.xml>`: run a dedicated multiplayer server (see `default_server.cfg`);
* `-connect <host:port>` and `-nick <name>`: join a server directly.

## Testing

See [docs/testing.md](docs/testing.md) for the full regression set. In short:

* `./freeft_tests` runs the unit tests. Most of them need only the repository's own `data/`.
* `./freeft_sp_test` loads and simulates the converted maps and runs the single-player checks
  (`--all`, `--endings all`, `--navi all`, `--ladders all`, `--arrivals all`, ...).
* `./freeft_mp_stress` runs a server and bot clients in one process (`--desync`, `--hosted`,
  `--chems`, ...).

`freeft_sp_test` and `freeft_mp_stress` need the converted retail data.

## Repository layout

* `src/`: the engine, game, converter and test programs;
* `data/`: FreeFT's own data (see above); the converted retail data goes here too;
* `tools/`: scripts that generated the checked-in tables from retail data, code formatting,
  release packaging (`tools/release/`) and older test harnesses (see
  [docs/tools.md](docs/tools.md));
* `.github/workflows/`: CI builds, release packages and dependency packages (see
  [docs/release.md](docs/release.md));
* `docs/`: this fork's documentation;
* `plan/`, `todo.txt`, `bugs.txt`: the original FreeFT author's plans and notes, kept as history.

## Credits and license

FreeFT was created by **Krzysztof Jakubowski** (nadult), who wrote the engine this port is built
on, and libfwk. Upstream files keep his copyright notices with fork modification notices; new files are Copyright (C) 2026 Peter Dowdy.

FreeFT is licensed under the GNU General Public License v3; see [license.txt](license.txt).
Fallout Tactics is a game by Micro Forte, published by Interplay. Its data is not part of this
project: you need your own copy of the game.

### Libraries and resources

* **libfwk and its dependencies**, used under the MIT license.
  [https://github.com/nadult/libfwk](https://github.com/nadult/libfwk) (this fork's copy:
  [https://github.com/PeterDowdy/libfwk](https://github.com/PeterDowdy/libfwk))
* **mpg123**, used under the LGPL 2.1 license. [https://www.mpg123.de/](https://www.mpg123.de/)
* **libzip**, used under the BSD 3-clause license. [https://libzip.org/](https://libzip.org/)
* **Fonts**: Liberation (SIL Open Font License) and Transformers (freeware), converted to bitmaps
  with [BMFont](http://www.angelcode.com/products/bmfont/). The retail screens use the retail
  bitmap fonts from the converted data.

### Disclaimer

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL COPYRIGHT HOLDER BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
