#!/usr/bin/env python3
"""Generate pre-built ARM VM assembly and headers for LuaJIT 2.1 on Symbian S60v3.

Compiles LuaJIT's minilua for the host and buildvm as a 32-bit wasm32-wasi
module with Zig, then runs buildvm through Node's WASI implementation. WebAssembly
has 32-bit pointers, so the generated offsets match Symbian's 32-bit ARM EABI
layout on any host. The generated files are committed under targets/; normal
builds do not run this tool.
"""
import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

TARGETS_DIR = Path(__file__).resolve().parent
PROJECT = TARGETS_DIR.parent
sys.path.insert(0, str(PROJECT))
from build import LUAJIT_COMMIT, fetch_luajit  # noqa: E402
from deps import (  # noqa: E402
    GENERATED_FILES as BASE_GENERATED_FILES,
    TARGETS,
    ZIG_VERSION,
    ensure_system_tools,
    ensure_zig,
    missing_files,
    patch_stamp,
    stamp_matches,
    unlink_files,
)

LUAJIT_DIR = PROJECT / "build" / "luajit"
SRC = LUAJIT_DIR / "src"
PATCH_FILE = PROJECT / "patches" / "symbian.patch"
HOST_CACHE = PROJECT / "build" / "host_wasm"
WASI_RUNNER = PROJECT / "assets" / "wasi_run.mjs"

GENERATED_FILES = [*BASE_GENERATED_FILES, "luajit_relver.txt"]

CLEAN_FILES = [
    *GENERATED_FILES,
    "host/buildvm_arch.h",
]

XCFLAGS = "-DLUAJIT_DISABLE_FFI -DLUAJIT_NO_UNWIND -DLUAJIT_SECURITY_PRNG=0 -DLUAJIT_SECURITY_MCODE=0"
LIB_SRCS = (
    "lib_base.c",
    "lib_math.c",
    "lib_bit.c",
    "lib_string.c",
    "lib_table.c",
    "lib_io.c",
    "lib_os.c",
    "lib_package.c",
    "lib_debug.c",
    "lib_jit.c",
    "lib_ffi.c",
    "lib_buffer.c",
)
BUILDVM_TARGETS = (
    ("elfasm", "lj_vm.S", ()),
    ("bcdef", "lj_bcdef.h", LIB_SRCS),
    ("ffdef", "lj_ffdef.h", LIB_SRCS),
    ("libdef", "lj_libdef.h", LIB_SRCS),
    ("recdef", "lj_recdef.h", LIB_SRCS),
    ("vmdef", "jit/vmdef.lua", LIB_SRCS),
    ("folddef", "lj_folddef.h", ("lj_opt_fold.c",)),
)


def _clean_src() -> None:
    unlink_files(SRC, CLEAN_FILES)


def find_minilua_cc() -> str | None:
    for name in ("cc", "gcc", "clang"):
        cc = shutil.which(name)
        if cc:
            return cc
    return None


def build_minilua(cc: str) -> Path | None:
    cache = HOST_CACHE / "minilua"
    stamp_file = HOST_CACHE / "minilua.stamp"
    stamp = patch_stamp(
        LUAJIT_COMMIT,
        PATCH_FILE,
        f"minilua native {platform.system()} {platform.machine()} {Path(cc).name}",
    )
    if cache.is_file() and stamp_matches(stamp_file, stamp):
        return cache

    HOST_CACHE.mkdir(parents=True, exist_ok=True)
    tmp = cache.with_name(cache.name + ".tmp")
    print("[luajit-gen] compiling native minilua ...")
    r = subprocess.run(
        [cc, "-O2", str(SRC / "host" / "minilua.c"), "-o", str(tmp), "-lm"],
        cwd=SRC,
    )
    if r.returncode != 0:
        tmp.unlink(missing_ok=True)
        print("[luajit-gen] failed to compile native minilua", file=sys.stderr)
        return None
    tmp.chmod(tmp.stat().st_mode | 0o111)
    os.replace(tmp, cache)
    stamp_file.write_text(f"{stamp}\n", encoding="utf-8")
    return cache


def _dasm_flags(lj_ver: int, lj_hasfpu: int) -> list[str]:
    flags = ["-D", "ENDIAN_LE", "-D", "JIT", "-D", "DUALNUM"]
    if lj_hasfpu:
        flags += ["-D", "FPU"]
    flags += ["-D", "NO_UNWIND", "-D", f"VER={lj_ver}"]
    return flags


def generate_dynasm_arch(minilua: Path, lj_ver: int, lj_hasfpu: int) -> bool:
    cmd = [
        str(minilua),
        "../dynasm/dynasm.lua",
        *_dasm_flags(lj_ver, lj_hasfpu),
        "-o",
        "host/buildvm_arch.h",
        "vm_arm.dasc",
    ]
    r = subprocess.run(cmd, cwd=SRC)
    if r.returncode != 0:
        print("[luajit-gen] dynasm generation failed", file=sys.stderr)
        return False
    return True


def _buildvm_cache(target: str, lj_ver: int, lj_hasfpu: int) -> tuple[Path, Path, str]:
    cache_dir = HOST_CACHE / "buildvm" / target
    stamp_file = cache_dir / "buildvm.stamp"
    stamp = patch_stamp(
        LUAJIT_COMMIT,
        PATCH_FILE,
        f"wasm32-wasi {target} ver={lj_ver} fpu={lj_hasfpu} zig={ZIG_VERSION} xcflags={XCFLAGS}",
    )
    return cache_dir / "buildvm.wasm", stamp_file, stamp


def build_buildvm_wasm(target: str, lj_ver: int, lj_hasfpu: int, zig: Path) -> Path | None:
    wasm, stamp_file, stamp = _buildvm_cache(target, lj_ver, lj_hasfpu)
    if wasm.is_file() and stamp_matches(stamp_file, stamp):
        return wasm

    wasm.parent.mkdir(parents=True, exist_ok=True)
    tmp = wasm.with_name(wasm.name + ".tmp")
    print(f"[luajit-gen] compiling cached wasm32-wasi buildvm ({target}) ...")
    cmd = [
        str(zig),
        "cc",
        "-target",
        "wasm32-wasi",
        "-O2",
        "-fshort-enums",
        "-funsigned-char",
        *XCFLAGS.split(),
        "-DLUAJIT_TARGET=LUAJIT_ARCH_arm",
        f"-DLJ_ARCH_VERSION={lj_ver}",
        f"-DLJ_ARCH_HASFPU={lj_hasfpu}",
        "-DLJ_ABI_SOFTFP=1",
        "-DLUAJIT_OS=LUAJIT_OS_OTHER",
        "-I.",
        "-o",
        str(tmp),
        "host/buildvm.c",
        "host/buildvm_asm.c",
        "host/buildvm_peobj.c",
        "host/buildvm_lib.c",
        "host/buildvm_fold.c",
        "-lm",
    ]
    r = subprocess.run(cmd, cwd=SRC)
    if r.returncode != 0:
        tmp.unlink(missing_ok=True)
        print(f"[luajit-gen] failed to compile buildvm.wasm ({target})", file=sys.stderr)
        return None
    os.replace(tmp, wasm)
    stamp_file.write_text(f"{stamp}\n", encoding="utf-8")
    return wasm


def run_buildvm(buildvm: Path, node: str, mode: str, outfile: str, inputs: tuple[str, ...]) -> bool:
    cmd = [
        node,
        "--no-warnings",
        str(WASI_RUNNER),
        str(buildvm),
        "-m",
        mode,
        "-o",
        outfile,
        *inputs,
    ]
    r = subprocess.run(cmd, cwd=SRC)
    if r.returncode != 0:
        print(f"[luajit-gen] buildvm failed in mode {mode}", file=sys.stderr)
        return False
    return True


def gen_one(target: str, zig: Path, node: str, minilua: Path) -> int:
    spec = TARGETS[target]
    lj_ver, lj_hasfpu = spec.lj_ver, spec.lj_hasfpu
    gen_dir = TARGETS_DIR / target

    # Clear prior outputs so everything is regenerated for this target.
    _clean_src()
    try:
        (gen_dir / "jit").mkdir(parents=True, exist_ok=True)
        print(f"[luajit-gen] target={target} (LJ_ARCH_VERSION={lj_ver} LJ_ARCH_HASFPU={lj_hasfpu}) ...", flush=True)

        relver = LUAJIT_DIR / ".relver"
        if not relver.is_file():
            print(f"[luajit-gen] missing LuaJIT relver file: {relver}", file=sys.stderr)
            return 1
        shutil.copy2(relver, SRC / "luajit_relver.txt")

        if subprocess.run([str(minilua), "host/genversion.lua"], cwd=SRC).returncode != 0:
            print("[luajit-gen] genversion failed", file=sys.stderr)
            return 1

        buildvm, stamp_file, stamp = _buildvm_cache(target, lj_ver, lj_hasfpu)
        if not (buildvm.is_file() and stamp_matches(stamp_file, stamp)):
            if not generate_dynasm_arch(minilua, lj_ver, lj_hasfpu):
                return 1
            built = build_buildvm_wasm(target, lj_ver, lj_hasfpu, zig)
            if built is None:
                return 1
            buildvm = built

        for mode, outfile, inputs in BUILDVM_TARGETS:
            if not run_buildvm(buildvm, node, mode, outfile, inputs):
                return 1

        for rel in GENERATED_FILES:
            dest = gen_dir / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(SRC / rel, dest)
    finally:
        _clean_src()

    missing = missing_files(gen_dir, GENERATED_FILES)
    if missing:
        for rel in missing:
            print(f"[luajit-gen] missing generated file: {gen_dir / rel}", file=sys.stderr)
        return 1

    print(f"[luajit-gen] generated files ({target}):")
    for p in sorted(gen_dir.rglob("*")):
        if p.is_file():
            print(f"  {p.stat().st_size:8d}  {p.relative_to(gen_dir)}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate ARM VM assembly and headers for LuaJIT on Symbian S60v3.")
    ap.add_argument(
        "--target",
        choices=[*TARGETS, "all"],
        default=os.environ.get("SYMBIAN_TARGET") or None,
        help="Target to generate, or 'all' (or set SYMBIAN_TARGET)",
    )
    ap.add_argument("-y", "--yes", action="store_true", help="Auto-confirm local downloads")
    args = ap.parse_args()

    if not args.target:
        ap.error("--target is required (choose from: " + ", ".join([*TARGETS, "all"]) + ")")

    ensure_system_tools(["node"], "running the WASM buildvm target generator")
    node = shutil.which("node")
    if not node:
        print("[luajit-gen] node not found", file=sys.stderr)
        return 1

    cc = find_minilua_cc()
    if not cc:
        print(
            "[luajit-gen] no C compiler (cc/gcc/clang) found; needed to build native minilua. "
            "Install Xcode Command Line Tools (macOS) or build-essential (Linux).",
            file=sys.stderr,
        )
        return 1

    zig = ensure_zig(auto_yes=args.yes)
    fetch_luajit(auto_yes=args.yes)
    minilua = build_minilua(cc)
    if minilua is None:
        return 1

    targets = list(TARGETS) if args.target == "all" else [args.target]
    for t in targets:
        if gen_one(t, zig, node, minilua) != 0:
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
