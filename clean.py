#!/usr/bin/env python3
"""Remove local build artifacts and cache files from LuaJitPort.

Never touches committed files under targets/.
"""
import argparse
import shutil
import sys
from pathlib import Path

PROJECT = Path(__file__).resolve().parent
sys.path.insert(0, str(PROJECT))
from deps import TARGETS  # noqa: E402

BUILD = PROJECT / "build"


def rm_path(path: Path) -> None:
    if path.is_dir():
        shutil.rmtree(path)
        print(f"[clean] removed dir:  {path.relative_to(PROJECT)}")
    elif path.exists():
        path.unlink()
        print(f"[clean] removed file: {path.relative_to(PROJECT)}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Clean local LuaJitPort build artifacts.")
    ap.add_argument(
        "--all",
        action="store_true",
        help="Also remove build/tools, build/luajit, build/host_native, and build/host_wasm",
    )
    ap.add_argument("--sdk", action="store_true", help="Also remove build/s60_sdk (~355 MB re-download)")
    args = ap.parse_args()

    for cache_dir in PROJECT.rglob("__pycache__"):
        rm_path(cache_dir)
    for f in PROJECT.rglob("*.pyc"):
        rm_path(f)

    if BUILD.is_dir():
        for f in BUILD.rglob(".DS_Store"):
            rm_path(f)
        for name in TARGETS:
            rm_path(BUILD / name)
        for prefix in ("test", "repl", "minimal"):
            for name in TARGETS:
                rm_path(BUILD / f"{prefix}_{name}")
        if args.all:
            for rel in ("tools", "luajit", "host_native", "host_wasm"):
                rm_path(BUILD / rel)
            for tarball in BUILD.glob("luajit-*.tar.gz"):
                rm_path(tarball)
        if args.sdk:
            rm_path(BUILD / "s60_sdk")

    return 0


if __name__ == "__main__":
    sys.exit(main())
