#!/usr/bin/env python3
# Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
# This file is part of FreeFT. See license.txt for details.

# Makes a release package (zip on Windows, tar.gz on Linux & macOS) out of a Release build.
#
# The package holds the FreeFT programs, the files that are tracked in git under data/ and docs/,
# the license, the readmes and the licenses of the bundled libraries. It never holds converted
# retail data: tracked files are taken with 'git archive', not from the working tree.
#
# Run it from anywhere, after building (the executables are in the repository root):
#   python3 tools/release/package.py --version retail-parity-1.0.0 --out dist

import argparse, glob, io, os, platform, shutil, subprocess, sys, tarfile, zipfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

# Shipped programs; all of them must be built
PROGRAMS = [
    "freeft",
    "convert",
    "editor",
    "lobby_server",
    "freeft_tests",
    "freeft_sp_test",
    "freeft_mp_stress",
]

# Tracked files and directories copied from git (HEAD)
TRACKED = ["data", "docs", "license.txt", "readme.md", "default_server.cfg"]


def host_platform() -> str:
    if os.name == "nt":
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    return "linux"


def host_arch() -> str:
    machine = platform.machine().lower()
    if machine in ["arm64", "aarch64"]:
        return "arm64"
    if machine in ["amd64", "x86_64", "x64"]:
        return "x64"
    return machine


def run(cmd: list[str], **kwargs) -> subprocess.CompletedProcess:
    print("  $ " + " ".join(cmd))
    return subprocess.run(cmd, check=True, **kwargs)


def copy_tracked_files(stage_dir: str):
    print("Copying tracked files: " + ", ".join(TRACKED))
    tar_data = subprocess.run(
        ["git", "-C", ROOT, "archive", "--format=tar", "HEAD", "--"] + TRACKED,
        check=True,
        stdout=subprocess.PIPE,
    ).stdout
    with tarfile.open(fileobj=io.BytesIO(tar_data)) as tar:
        tar.extractall(stage_dir, filter="data")


def find_msvc_runtime_dlls() -> list[str]:
    vswhere = os.path.join(
        os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
        "Microsoft Visual Studio",
        "Installer",
        "vswhere.exe",
    )
    vs_path = subprocess.run(
        [vswhere, "-latest", "-products", "*", "-property", "installationPath"],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    ).stdout.strip()
    pattern = os.path.join(vs_path, "VC", "Redist", "MSVC", "*", "x64", "Microsoft.VC*.CRT")
    crt_dirs = sorted(glob.glob(pattern))
    if not crt_dirs:
        raise RuntimeError(f"MSVC runtime not found: {pattern}")
    dlls = []
    for name in ["msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"]:
        path = os.path.join(crt_dirs[-1], name)
        if not os.path.isfile(path):
            raise RuntimeError(f"Missing MSVC runtime library: {path}")
        dlls.append(path)
    return dlls


def copy_licenses(stage_dir: str, plat: str, moltenvk_dir: str):
    lic_dir = os.path.join(stage_dir, "licenses")
    os.makedirs(lic_dir, exist_ok=True)
    sources = [(os.path.join(ROOT, "libfwk", "license.txt"), "libfwk.txt")]
    for path in sorted(glob.glob(os.path.join(ROOT, "libfwk", "extern", "*-license.txt"))):
        sources.append((path, "libfwk-" + os.path.basename(path)))
    sdl_license = os.path.join(ROOT, "dependencies", "lib", "SDL3-license.txt")
    if os.path.isfile(sdl_license):
        sources.append((sdl_license, "SDL3.txt"))
    if plat == "macos":
        sources.append((os.path.join(moltenvk_dir, "LICENSE"), "MoltenVK.txt"))
    for src, name in sources:
        shutil.copyfile(src, os.path.join(lic_dir, name))


def make_readme(stage_dir: str, version: str, plat: str):
    with open(os.path.join(ROOT, "tools", "release", "README.txt"), "r", encoding="utf-8") as f:
        text = f.read()
    text = text.replace("@VERSION@", version).replace("@PLATFORM@", plat)
    newline = "\r\n" if plat == "windows" else "\n"
    with open(os.path.join(stage_dir, "README.txt"), "w", encoding="utf-8", newline=newline) as f:
        f.write(text)


def make_archive(stage_dir: str, out_dir: str, name: str, plat: str) -> str:
    if plat == "windows":
        path = os.path.join(out_dir, name + ".zip")
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            for dir_path, dir_names, file_names in os.walk(stage_dir):
                dir_names.sort()
                for file_name in sorted(file_names):
                    full = os.path.join(dir_path, file_name)
                    zf.write(full, os.path.relpath(full, out_dir))
    else:
        path = os.path.join(out_dir, name + ".tar.gz")
        with tarfile.open(path, "w:gz", compresslevel=9) as tar:
            tar.add(stage_dir, arcname=name)
    return path


def main():
    parser = argparse.ArgumentParser(description="Makes a FreeFT release package")
    parser.add_argument("--version", required=True, help="e.g. retail-parity-1.0.0")
    parser.add_argument("--out", default="dist", help="output directory")
    parser.add_argument(
        "--platform", default=host_platform(), choices=["windows", "linux", "macos"]
    )
    parser.add_argument("--arch", default=host_arch())
    parser.add_argument(
        "--moltenvk", help="macOS: directory with libMoltenVK.dylib and LICENSE (MoltenVK)"
    )
    args = parser.parse_args()

    plat = args.platform
    name = f"FreeFT-{args.version}-{plat}-{args.arch}"
    out_dir = os.path.abspath(args.out)
    stage_dir = os.path.join(out_dir, name)
    if os.path.exists(stage_dir):
        shutil.rmtree(stage_dir)
    os.makedirs(stage_dir)
    print(f"Packaging: {name}")

    exe_suffix = ".exe" if plat == "windows" else ""
    for prog in PROGRAMS:
        src = os.path.join(ROOT, prog + exe_suffix)
        if not os.path.isfile(src):
            raise RuntimeError(f"Program not built: {src}")
        dst = os.path.join(stage_dir, prog + exe_suffix)
        shutil.copy2(src, dst)
        if plat == "linux":
            run(["strip", "--strip-unneeded", dst])

    copy_tracked_files(stage_dir)
    make_readme(stage_dir, args.version, plat)

    if plat == "windows":
        for dll in find_msvc_runtime_dlls():
            shutil.copy2(dll, stage_dir)
    if plat == "macos":
        if not args.moltenvk:
            raise RuntimeError("--moltenvk is required on macOS")
        shutil.copy2(os.path.join(args.moltenvk, "libMoltenVK.dylib"), stage_dir)
    copy_licenses(stage_dir, plat, args.moltenvk)

    archive = make_archive(stage_dir, out_dir, name, plat)
    size = os.path.getsize(archive)
    print(f"Package: {archive} ({size / (1024 * 1024):.1f} MiB)")


if __name__ == "__main__":
    main()
