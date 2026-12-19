FreeFT @VERSION@ (@PLATFORM@)
=============================================

FreeFT is a port of Fallout Tactics: Brotherhood of Steel 1.27. It plays the retail campaign and
multiplayer modes on your own copy of the game: this package contains no Fallout Tactics data.
Source code, documentation and issues: https://github.com/PeterDowdy/FreeFT

See readme.md for the full description and docs/retail-parity.md for the known differences from
the retail game.


What you need
-------------

* Fallout Tactics: Brotherhood of Steel, patched to 1.27 (the GOG and Steam versions are 1.27).
* A GPU and driver with Vulkan 1.2 support.
    - Windows, Linux: the GPU vendor's driver (Linux: Mesa or the NVIDIA driver, with the
      Vulkan loader, libvulkan.so.1, installed).
    - macOS (Apple Silicon, macOS 13 or newer): Vulkan runs on Metal through MoltenVK, which is
      included (libMoltenVK.dylib).
* Linux: a 64-bit distribution with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 or
  newer), X11 or Wayland, and OpenSSL 3 (libssl.so.3, used by convert).
* Optional: ffmpeg on the PATH, to play the retail movies (Bink .bik files). Without it the
  movies are skipped. Windows: put ffmpeg.exe next to freeft.exe or on the PATH. Linux: install
  your distribution's ffmpeg package. macOS: brew install ffmpeg.


Getting started
---------------

All programs work in the folder they are in: run them from this folder (the one with data/).

1. Convert your retail data. This writes the converted files into data/ and takes a few minutes:

     Windows:        convert.exe -p "C:\Path\To\Fallout Tactics" all
                     (convert.exe with no arguments looks for the install itself)
     Linux / macOS:  ./convert -p "/path/to/Fallout Tactics" all

   The path is the install folder, the one that contains core/.

2. Start the game:

     Windows:        freeft.exe
     Linux / macOS:  ./freeft

   Options: -res <w> <h>, -fullscreen, -nosound, -nomusic, -server <config>, -connect <host:port>.

Settings (data/config.xml) and saves (data/saves/) are kept in data/.

macOS: the programs are not signed by Apple. After unpacking, clear the quarantine flag once,
from a terminal in this folder:

     xattr -dr com.apple.quarantine .


Programs
--------

  freeft            the game
  convert           converts the retail game data into data/
  editor            FreeFT's own map / tile editor (not the retail mission editor)
  lobby_server      FreeFT's server-list service for multiplayer
  freeft_tests      unit tests (need only the data/ shipped here)
  freeft_sp_test    single-player checks on the converted maps (e.g. ./freeft_sp_test --all)
  freeft_mp_stress  multiplayer server / client checks

docs/testing.md describes the test programs.


License
-------

FreeFT is free software under the GNU General Public License v3 (license.txt). It was created by
Krzysztof Jakubowski. The programs include these libraries, linked statically: libfwk (MIT),
SDL3 (zlib), OpenAL Soft (LGPL 2), mpg123 (LGPL 2.1), libzip (BSD 3-clause), FreeType (FreeType
license), Ogg / Vorbis (BSD 3-clause), shaderc / glslang / SPIRV-Tools (Apache 2.0 and others)
and zlib (zlib); on macOS also MoltenVK (Apache 2.0, libMoltenVK.dylib), and on Windows the
Microsoft Visual C++ runtime DLLs. licenses/ has the license texts of libfwk and the code it
includes (and of MoltenVK on macOS). The source code of FreeFT and libfwk, and the exact library
versions, are at https://github.com/PeterDowdy/FreeFT.

Fallout Tactics is a game by Micro Forte, published by Interplay. Its data is not part of FreeFT.
