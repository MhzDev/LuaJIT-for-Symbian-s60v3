#!/usr/bin/env python3
"""Cross-build LuaJIT 2.1 as a static library for Symbian S60v3."""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

PROJECT = Path(__file__).resolve().parent
sys.path.insert(0, str(PROJECT))
import deps  # noqa: E402
from deps import GENERATED_FILES, SYM_DEFS, TARGETS, missing_files, patch_stamp, run, sdk_inc_flags, stamp_matches, unlink_files  # noqa: E402

SRC = PROJECT / "build" / "luajit" / "src"

LUAJIT_COMMIT = "b82d612fe6d4d9901e63cb9fb9d7ddd201b03180"
LUAJIT_URL = f"https://github.com/LuaJIT/LuaJIT/archive/{LUAJIT_COMMIT}.tar.gz"
LUAJIT_SHA256 = "f3d3ac2702e8fac5e7db30d8ac8092e5180113f769d6f5ae0ac88d1f79c2ae9e"

EXPORT_HEADERS = ["lua.h", "lualib.h", "lauxlib.h", "luaconf.h", "luajit.h"]


def fetch_luajit(auto_yes: bool = False) -> None:
    build_dir = PROJECT / "build"
    tarball = build_dir / f"luajit-{LUAJIT_COMMIT}.tar.gz"
    dest = build_dir / "luajit"
    patch_file = PROJECT / "patches" / "symbian.patch"
    stamp_file = dest / ".patched_stamp"

    if not patch_file.is_file():
        sys.exit(f"[luajit-fetch] missing patch file: {patch_file}")

    stamp = patch_stamp(LUAJIT_COMMIT, patch_file)

    if (dest / "src" / "lj_arch.h").is_file() and stamp_matches(stamp_file, stamp):
        return

    build_dir.mkdir(parents=True, exist_ok=True)
    if not tarball.is_file():
        if not deps.confirm_local(
            f"Download LuaJIT 2.1 source into {dest}?",
            auto_yes=auto_yes,
        ):
            sys.exit("[luajit-fetch] Aborted by user.")
        print(f"[luajit-fetch] downloading LuaJIT {LUAJIT_COMMIT} ...")
        deps.download_file(LUAJIT_URL, tarball, sha256=LUAJIT_SHA256)
    else:
        deps.verify_sha256(tarball, LUAJIT_SHA256)

    print("[luajit-fetch] extracting and patching LuaJIT into build/luajit/ ...")
    with tempfile.TemporaryDirectory(prefix=".luajit-extract.", dir=build_dir) as tmp:
        tmp_path = Path(tmp)
        deps.extract_tar(tarball, tmp_path)
        unpacked = tmp_path / f"LuaJIT-{LUAJIT_COMMIT}"
        if not (unpacked / "src").is_dir():
            sys.exit(f"[luajit-fetch] unexpected archive layout in {tarball}")

        with patch_file.open("rb") as pf:
            subprocess.run(["patch", "-p1", "-d", str(unpacked)], stdin=pf, check=True)

        if dest.exists():
            shutil.rmtree(dest)
        shutil.move(str(unpacked), str(dest))
        stamp_file.write_text(f"{stamp}\n", encoding="utf-8")

    print(f"[luajit-fetch] ready: {dest}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Cross-build LuaJIT 2.1 for Symbian S60v3.")
    ap.add_argument(
        "--target",
        choices=list(TARGETS),
        default=os.environ.get("SYMBIAN_TARGET") or None,
        help="Target CPU/FPU profile (required unless --fetch-only; or set SYMBIAN_TARGET)",
    )
    ap.add_argument(
        "--sdk",
        default=os.environ.get("SYMBIAN_SDK") or None,
        help="Path to S60 SDK Epoc32 directory (auto-downloads into build/s60_sdk/ if omitted)",
    )
    ap.add_argument("--clean", action="store_true", help="Clean target objects before building")
    ap.add_argument("--fetch-only", action="store_true", help="Fetch and patch LuaJIT source only")
    ap.add_argument("-y", "--yes", action="store_true", help="Auto-confirm local downloads into build/")
    args = ap.parse_args()

    if args.fetch_only:
        fetch_luajit(auto_yes=args.yes)
        return 0

    if not args.target:
        ap.error("--target is required (choose from: " + ", ".join(TARGETS) + ")")

    deps.ensure_system_tools(["arm-none-eabi-gcc"], "cross-compiling LuaJIT for Symbian ARM")
    sdk = deps.ensure_sdk(args.sdk, require_libs=False, auto_yes=args.yes)

    profile = TARGETS[args.target]
    arch_flags = profile.arch
    fpu_flags = profile.fpu
    sym_defs = [*SYM_DEFS, profile.marm_def]
    lj_defs = profile.lj_defs

    gen_dir = PROJECT / "targets" / args.target
    build_dir = PROJECT / "build" / args.target
    obj_dir = build_dir / "obj"
    out_dir = build_dir / "lib"
    inc_dir = build_dir / "include"
    obj_dir.mkdir(parents=True, exist_ok=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    print(f"[luajit] target: {args.target}")

    cc = "arm-none-eabi-gcc"
    cxx = "arm-none-eabi-g++"
    ar = "arm-none-eabi-ar"
    gcc_include = subprocess.check_output([cc, "-print-file-name=include"], text=True).strip()

    inc_flags = [
        f"-I{PROJECT / 'src' / 'compat'}",
        *sdk_inc_flags(sdk),
    ]
    prefix_h = str(PROJECT / "src" / "lj_sym_prefix.h")

    cxx_flags = [
        *arch_flags, *fpu_flags, "-O2", "-fno-math-errno", "-fomit-frame-pointer", "-g",
        "-ffunction-sections", "-fdata-sections",
        *sym_defs,
        "-fshort-enums", "-fshort-wchar", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics",
        "-nostdinc", "-isystem", gcc_include,
        "-std=gnu++98", "-fpermissive", "-D_UNICODE",
        f"-I{PROJECT / 'src'}",
        f"-I{gen_dir}",
        f"-I{SRC}",
        *inc_flags,
        "-include", prefix_h,
    ]

    glue_sources = ["lj_symbian_mcode", "lj_symbian_alloc", "lj_symbian_tune"]
    fetch_luajit(auto_yes=args.yes)

    if args.clean:
        print("[luajit] cleaning target objects")
        for f in obj_dir.glob("*.o"):
            f.unlink()
        lib_path = out_dir / "libluajit.a"
        if lib_path.exists():
            lib_path.unlink()

    # Verify pre-generated VM assembly and headers for the selected target.
    missing = missing_files(gen_dir, GENERATED_FILES)
    if missing:
        for rel in missing:
            print(f"[luajit] missing generated file: {gen_dir / rel}", file=sys.stderr)
        print(f"[luajit] run: python3 targets/generate.py --target {args.target}", file=sys.stderr)
        return 1

    # Remove any stale generated files in shared SRC so -I<gen_dir> is never shadowed.
    unlink_files(SRC, GENERATED_FILES)

    # Use LuaJIT's RChunk-backed allocator (lj_alloc) and pin target macros.
    xcflags = [
        *lj_defs,
        "-DLUAJIT_DISABLE_FFI",
        "-DLUAJIT_NO_UNWIND",
        "-DLUAJIT_SECURITY_PRNG=0",
        "-DLUAJIT_SECURITY_MCODE=0",
    ]

    print("[luajit] build mode: interpreter + JIT")
    print(f"[luajit] XCFLAGS: {' '.join(xcflags)}")

    c_flags = [
        *arch_flags, *fpu_flags, "-O2", "-fno-math-errno", "-fomit-frame-pointer", "-g",
        "-ffunction-sections", "-fdata-sections",
        *sym_defs,
        f"-I{gen_dir}",
        f"-I{SRC}",
        *inc_flags,
        "-std=gnu99", "-fshort-enums", "-fshort-wchar", "-nostdinc", "-isystem", gcc_include,
        "-Wno-builtin-declaration-mismatch",
        "-include", prefix_h,
    ]

    objs: list[str] = []

    print("[luajit] assembling generated lj_vm.S ...")
    vm_obj = obj_dir / "lj_vm.o"
    run([
        cc, *arch_flags, *fpu_flags, *sym_defs, *lj_defs,
        "-nostdinc", "-isystem", gcc_include, "-include", prefix_h,
        "-c", str(gen_dir / "lj_vm.S"), "-o", str(vm_obj),
    ])
    objs.append(str(vm_obj))

    print("[luajit] compiling target sources ...")
    for c_file in sorted(SRC.glob("*.c")):
        if c_file.stem in ("luajit", "ljamalg"):
            continue
        obj = obj_dir / f"{c_file.stem}.o"
        run([cc, *c_flags, *xcflags, "-c", str(c_file), "-o", str(obj)])
        objs.append(str(obj))

    print("[luajit] compiling standalone weak C99 compat shims ...")
    compat_obj = obj_dir / "lj_symbian_compat.o"
    run([cc, *c_flags, "-c", str(PROJECT / "src" / "lj_symbian_compat.c"), "-o", str(compat_obj)])
    objs.append(str(compat_obj))

    print("[luajit] compiling Symbian mcode + allocator glue ...")
    for name in glue_sources:
        obj = obj_dir / f"{name}.o"
        run([cxx, *cxx_flags, "-c", str(PROJECT / "src" / f"{name}.cpp"), "-o", str(obj)])
        objs.append(str(obj))

    print("[luajit] archiving ...")
    lib_path = out_dir / "libluajit.a"
    if lib_path.exists():
        lib_path.unlink()
    run([ar, "rcus", str(lib_path), *objs])

    if inc_dir.exists():
        shutil.rmtree(inc_dir)
    inc_dir.mkdir(parents=True, exist_ok=True)
    for h in EXPORT_HEADERS:
        src_h = (gen_dir / h) if h == "luajit.h" else (SRC / h)
        shutil.copy2(src_h, inc_dir / h)
    shutil.copy2(PROJECT / "src" / "luajit_symbian.h", inc_dir / "luajit_symbian.h")
    compat_dst = inc_dir / "compat"
    shutil.copytree(PROJECT / "src" / "compat", compat_dst)
    (inc_dir / "jit").mkdir(parents=True, exist_ok=True)
    shutil.copy2(gen_dir / "jit" / "vmdef.lua", inc_dir / "jit" / "vmdef.lua")

    print(f"[luajit] built: {lib_path} ({lib_path.stat().st_size} bytes)")
    print(f"[luajit] headers: {inc_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
