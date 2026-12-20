# Release builds

GitHub Actions builds FreeFT packages for three systems:

| Package | Built on | Runs on |
|---|---|---|
| `FreeFT-<version>-windows-x64.zip` | `windows-2022`, clang-cl | Windows 10 / 11, x64 |
| `FreeFT-<version>-linux-x64.tar.gz` | `ubuntu-22.04`, gcc 12 | Linux x64 with glibc 2.35 or newer |
| `FreeFT-<version>-macos-arm64.tar.gz` | `macos-15`, Apple clang | macOS 13 or newer, Apple Silicon |

`<version>` is the tag without its `v` (`retail-parity-1.0.0` for the tag
`retail-parity-v1.0.0`), or `dev-<commit>` for builds that are not of a tag.

## Cutting a release

1. Make sure the commit to release is on the right branch (`retail-parity` for the retail-exact
   line) and that its `test` workflow run is green: it builds and packages all three systems.
2. Tag it and push the tag:

   ```
   git tag -a retail-parity-v1.0.0 -m "FreeFT retail parity 1.0.0" <commit>
   # or, for the bugfix line: git tag -a retail-bugfix-v1.0.0 -m "FreeFT retail bugfix 1.0.0" <commit>
   git push origin retail-parity-v1.0.0
   ```

3. The `release` workflow (`.github/workflows/release.yml`) starts on the tag. It builds the
   three packages, writes `SHA256SUMS`, creates the GitHub release of the tag (title
   "FreeFT retail parity 1.0.0", notes with the package table) and attaches the four files.
   It takes about 15 minutes; on macOS it can take 40 minutes when the dependency packages
   have to be built (see below).

If the release already exists (made by hand, or a re-run), the workflow keeps its title and
notes and replaces the files. To rebuild the packages of a tag, re-run the workflow run of that
tag. A release is not made for a failed build: fix it, move the tag, push it again
(`git push -f origin <tag>`).

`release` can also be started by hand (Actions, release, Run workflow, or
`gh workflow run release.yml --ref <branch>`). It then only builds the packages, as workflow
artifacts, and publishes nothing. GitHub offers this only once `release.yml` is on the default
branch (`main`); the tag trigger works from any branch, since a tag push runs the workflow file
of the tagged commit.

Tags matching `retail-parity-v*` (the retail-exact line) and `retail-bugfix-v*` (the line with
retail's bugs fixed, branch `retail-bugfix-1.0.0`) publish. The `main` line has no release tag pattern yet;
to publish it, add its pattern (e.g. `v*`) to `release.yml`, next to `retail-parity-v*`, and to
the `if:` of its `publish` job.

## What a package contains

`tools/release/package.py` makes the package from a Release build:

* the programs: `freeft`, `convert`, `editor`, `lobby_server`, `freeft_tests`,
  `freeft_sp_test`, `freeft_mp_stress` (`.exe` on Windows);
* the files tracked in git under `data/` and `docs/`, `license.txt`, `readme.md`,
  `default_server.cfg` (taken with `git archive`, so nothing that was converted or written into
  the working tree gets in);
* `README.txt` (from `tools/release/README.txt`): requirements and first steps;
* `licenses/`: libfwk and the code it includes; MoltenVK on macOS;
* Windows: the Visual C++ runtime DLLs (`msvcp140.dll`, `vcruntime140.dll`,
  `vcruntime140_1.dll`);
* macOS: `libMoltenVK.dylib` (Vulkan on Metal), from the MoltenVK release set by
  `MOLTENVK_VERSION` in `build.yml`.

A package never contains retail Fallout Tactics data. Users convert their own copy with
`convert`, inside the unpacked folder.

All other libraries are linked statically. The Linux programs need glibc 2.35, the Vulkan loader
(`libvulkan.so.1`, loaded at run time) and, for `convert`, OpenSSL 3 (`libssl.so.3`); libstdc++
is linked statically. The macOS programs need only system libraries and the bundled MoltenVK.

## Workflows

| Workflow | Runs on | Does |
|---|---|---|
| `build.yml` | called by the two below | builds, runs `freeft_tests`, packages, uploads the packages as artifacts |
| `test.yml` | every push, pull requests, by hand | `build.yml`, and a formatting check that does not fail the run |
| `release.yml` | `retail-parity-v*` tags; by hand (build only) | `build.yml`, then publishes the release |
| `build-packages.yml` | by hand; `main` pushes that change `dependencies.json` | builds dependency packages (below) |

CI has no retail data, so it runs only `freeft_tests`, not the tests that need converted maps
(see [testing.md](testing.md)).

## Dependency packages

`libfwk/tools/configure.py download-deps` downloads prebuilt dependency packages (zips) from
GitHub releases listed in `dependencies.json` (mpg123, libzip) and `libfwk/dependencies.json`
(SDL3, FreeType, OpenAL Soft, ogg / vorbis, shaderc, Vulkan headers, zlib):

| Release | Packages |
|---|---|
| PeterDowdy/FreeFT `windows-deps-1`, `linux-deps-1`, `macos-deps-1` | mpg123, libzip |
| PeterDowdy/libfwk `deps-windows-1`, `deps-linux-1`, `deps-macos-1` | libfwk's dependencies |

The macOS releases (`macos-deps-1`, `deps-macos-1`) hold the zips made by `build-packages.yml`
run 50530848636; their hashes are in the two `dependencies.json` files. When a platform's
packages are not downloadable, `build.yml` on macOS builds them with
`configure.py build-deps` (conan and CMake) and caches the result; Windows and Linux always
download.

To make new packages: run `build-packages.yml` by hand (its inputs are JSON lists of packages per
system; for macOS the libfwk packages can be listed too). Each package is a zip in the run's
artifacts. Its log ends with the `name:version:hash` line of each package. Create a release
with the zips (e.g. `macos-deps-2`), and put its URL and the `name:version:hash` lines into the
`package-caches` of the right `dependencies.json`.
