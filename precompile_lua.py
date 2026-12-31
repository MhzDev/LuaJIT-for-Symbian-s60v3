#!/usr/bin/env python3
"""Precompile a directory of .lua files into stripped 32-bit ARM LuaJIT bytecode.

Builds and caches a native host LuaJIT (using the local C compiler + make) and
uses LuaJIT's cross-FR2 bytecode loader to emit Symbian-compatible bytecode.
"""
import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

PROJECT = Path(__file__).resolve().parent
sys.path.insert(0, str(PROJECT))
from build import LUAJIT_COMMIT, fetch_luajit  # noqa: E402
from deps import confirm_local, patch_stamp, stamp_matches  # noqa: E402

PRECOMPILE_LUA = PROJECT / "assets" / "precompile.lua"
XCFLAGS = (
    "-DLUAJIT_NUMMODE=2 -DLUAJIT_DISABLE_FFI -DLUAJIT_DISABLE_JIT "
    "-DLUAJIT_SECURITY_PRNG=0 -DLUAJIT_SECURITY_MCODE=0"
)
GENERATED_HOST_FILES = (
    "host/buildvm_arch.h",
    "lj_vm.S",
    "lj_bcdef.h",
    "lj_ffdef.h",
    "lj_libdef.h",
    "lj_recdef.h",
    "lj_folddef.h",
    "luajit.h",
    "jit/vmdef.lua",
)


def native_toolchain() -> tuple[str, str, str] | None:
    system = platform.system()
    if system == "Darwin":
        target_sys = "Darwin"
        candidates = ("cc", "clang")
    elif system == "Linux":
        target_sys = "Linux"
        candidates = ("cc", "gcc", "clang")
    else:
        return None
    cc = None
    for name in candidates:
        cc = shutil.which(name)
        if cc:
            break
    make = shutil.which("make")
    if not cc or not make:
        return None
    return cc, make, target_sys


def build_native_host(
    host_bin: Path,
    stamp_file: Path,
    stamp_val: str,
    cc: str,
    make: str,
    target_sys: str,
) -> bool:
    env = os.environ.copy()
    macos_target = None
    if target_sys == "Darwin":
        macos_target = env.get("MACOSX_DEPLOYMENT_TARGET")
        if not macos_target:
            macos_target = platform.mac_ver()[0]
        if not macos_target:
            r = subprocess.run(
                ["sw_vers", "-productVersion"],
                capture_output=True,
                text=True,
            )
            macos_target = r.stdout.strip() if r.returncode == 0 else "11.0"
        env["MACOSX_DEPLOYMENT_TARGET"] = macos_target

    jobs = os.cpu_count() or 4
    print(
        f"[luajit-bc] compiling native host luajit with -j{jobs} "
        f"({target_sys}, {Path(cc).name}) ...",
        flush=True,
    )
    with tempfile.TemporaryDirectory(prefix=".luajit-host.", dir=PROJECT / "build") as tmp:
        tmp_path = Path(tmp)
        lj_dir = tmp_path / "lj"
        shutil.copytree(PROJECT / "build" / "luajit", lj_dir, symlinks=True)
        src = lj_dir / "src"
        subprocess.run(
            [make, "clean"],
            cwd=src,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for name in GENERATED_HOST_FILES:
            (src / name).unlink(missing_ok=True)
        cmd = [
            make,
            f"-j{jobs}",
            "BUILDMODE=static",
            f"HOST_CC={cc}",
            f"CC={cc}",
            f"TARGET_SYS={target_sys}",
            f"XCFLAGS={XCFLAGS}",
        ]
        if macos_target:
            cmd.append(f"MACOSX_DEPLOYMENT_TARGET={macos_target}")
        log_file = tmp_path / "build.log"
        with log_file.open("w", encoding="utf-8") as log:
            r = subprocess.run(
                cmd,
                cwd=src,
                env=env,
                stdout=log,
                stderr=subprocess.STDOUT,
            )
        if r.returncode != 0:
            print("[luajit-bc] native host build failed:", file=sys.stderr)
            lines = log_file.read_text(encoding="utf-8", errors="replace").splitlines()
            print("\n".join(lines[-80:]), file=sys.stderr)
            return False
        built = src / "luajit"
        if not built.is_file():
            print("[luajit-bc] native host build produced no luajit binary", file=sys.stderr)
            return False
        host_bin.parent.mkdir(parents=True, exist_ok=True)
        tmp_bin = host_bin.with_name(host_bin.name + ".tmp")
        shutil.copy2(built, tmp_bin)
        tmp_bin.chmod(0o755)
        os.replace(tmp_bin, host_bin)
        stamp_file.write_text(f"{stamp_val}\n", encoding="utf-8")
    return True


def run_native_precompile(host_bin: Path, assets: Path, out: Path) -> int:
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".bc-out.", dir=out.parent) as tmp:
        staged_in = Path(tmp) / "assets"
        shutil.copytree(assets, staged_in, symlinks=True)
        r = subprocess.run([str(host_bin), str(PRECOMPILE_LUA), str(staged_in)])
        if r.returncode != 0:
            return r.returncode
        if out.is_dir() and not out.is_symlink():
            shutil.rmtree(out)
        elif out.exists() or out.is_symlink():
            out.unlink()
        shutil.move(str(staged_in), str(out))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets", required=True, help="Source directory containing .lua files")
    ap.add_argument("--out", required=True, help="Output directory for precompiled bytecode")
    ap.add_argument("--rebuild-host", action="store_true", help="Force rebuild cached host luajit binary")
    ap.add_argument("-y", "--yes", action="store_true", help="Auto-confirm overwriting an existing --out directory")
    args = ap.parse_args()
    assets = Path(args.assets).resolve()
    out = Path(args.out).resolve()
    if not assets.is_dir():
        print(f"[luajit-bc] missing source assets: {assets}", file=sys.stderr)
        return 1
    if not out.name or out in (out.parent, assets):
        print(f"[luajit-bc] refusing unsafe output path: {out}", file=sys.stderr)
        return 1
    if out.is_dir() and any(out.iterdir()):
        if not confirm_local(f"Replace existing non-empty output directory {out}?", auto_yes=args.yes):
            print("[luajit-bc] aborted.", file=sys.stderr)
            return 1
    out.parent.mkdir(parents=True, exist_ok=True)
    patch_file = PROJECT / "patches" / "symbian.patch"

    toolchain = native_toolchain()
    if toolchain is None:
        print(
            "[luajit-bc] no local C compiler/make found; install Xcode Command Line Tools "
            "(macOS) or build-essential (Linux).",
            file=sys.stderr,
        )
        return 1

    cc, make, target_sys = toolchain
    host_dir = PROJECT / "build" / "host_native"
    host_dir.mkdir(parents=True, exist_ok=True)
    stamp_val = patch_stamp(
        LUAJIT_COMMIT,
        patch_file,
        f"{XCFLAGS} native {target_sys} {platform.machine()} {Path(cc).name}",
    )
    stamp_file = host_dir / "luajit.xcflags"
    cached_bin = host_dir / "luajit"
    need_build = (
        args.rebuild_host
        or not cached_bin.is_file()
        or not stamp_matches(stamp_file, stamp_val)
    )
    if need_build:
        fetch_luajit(auto_yes=args.yes)
        if not build_native_host(cached_bin, stamp_file, stamp_val, cc, make, target_sys):
            print("[luajit-bc] native host build failed; see log above.", file=sys.stderr)
            return 1
    mode = "building & caching native host luajit + precompiling" if need_build else "using cached native host luajit, precompiling"
    print(f"[luajit-bc] {mode} {assets} -> {out} ...", flush=True)
    try:
        return run_native_precompile(cached_bin, assets, out)
    except OSError as exc:
        print(f"[luajit-bc] could not run cached native host luajit ({exc}); try --rebuild-host.", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
