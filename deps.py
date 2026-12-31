#!/usr/bin/env python3
"""Shared dependency checks, local download prompts, and SDK setup for LuaJitPort.

All downloaded/extracted dependencies are kept inside LuaJitPort/build/.
System-wide packages are never installed by these scripts; missing tools are reported
with the exact command for the user to run.
"""
import hashlib
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from collections.abc import Iterable
from dataclasses import dataclass
from pathlib import Path

PROJECT = Path(__file__).resolve().parent
SDK_URL = "https://archive.org/download/nokia_sdks_n_dev_tools/S60_3rd_sdk_fp1.zip"
DEFAULT_SDK = PROJECT / "build" / "s60_sdk" / "Epoc32"
ZIG_VERSION = "0.15.1"
ZIG_PLATFORMS: dict[tuple[str, str], tuple[str, str]] = {
    ("Darwin", "arm64"): (
        "aarch64-macos",
        "c4bd624d901c1268f2deb9d8eb2d86a2f8b97bafa3f118025344242da2c54d7b",
    ),
    ("Darwin", "x86_64"): (
        "x86_64-macos",
        "9919392e0287cccc106dfbcbb46c7c1c3fa05d919567bb58d7eb16bca4116184",
    ),
    ("Linux", "x86_64"): (
        "x86_64-linux",
        "c61c5da6edeea14ca51ecd5e4520c6f4189ef5250383db33d01848293bfafe05",
    ),
    ("Linux", "aarch64"): (
        "aarch64-linux",
        "bb4a8d2ad735e7fba764c497ddf4243cb129fece4148da3222a7046d3f1f19fe",
    ),
}

SYM_DEFS: tuple[str, ...] = (
    "-D__SYMBIAN32__", "-D__GCCE__", "-D__EPOC32__", "-D__MARM__",
    "-D__EABI__", "-D__EXE__", "-DNDEBUG",
)


@dataclass(frozen=True)
class TargetProfile:
    arch: tuple[str, ...]
    fpu: tuple[str, ...]
    marm_def: str
    elf2e32_fpu: str
    lj_ver: int
    lj_hasfpu: int
    lj_defs: tuple[str, ...]


TARGETS: dict[str, TargetProfile] = {
    "armv6-vfp": TargetProfile(
        arch=("-march=armv6", "-mtune=arm1136jf-s", "-marm", "-mno-unaligned-access"),
        fpu=("-mfpu=vfpv2", "-mfloat-abi=softfp"),
        marm_def="-D__MARM_ARMV6__",
        elf2e32_fpu="vfpv2",
        lj_ver=60,
        lj_hasfpu=1,
        lj_defs=(
            "-DLUAJIT_TARGET=LUAJIT_ARCH_ARM",
            "-DLJ_ARCH_VERSION=60",
            "-DLJ_ARCH_HASFPU=1",
            "-DLJ_ABI_SOFTFP=1",
        ),
    ),
    "armv6": TargetProfile(
        arch=("-march=armv6", "-mtune=arm1136j-s", "-marm", "-mno-unaligned-access"),
        fpu=("-mfloat-abi=soft",),
        marm_def="-D__MARM_ARMV6__",
        elf2e32_fpu="softvfp",
        lj_ver=60,
        lj_hasfpu=0,
        lj_defs=(
            "-DLUAJIT_TARGET=LUAJIT_ARCH_ARM",
            "-DLJ_ARCH_VERSION=60",
            "-DLJ_ARCH_HASFPU=0",
            "-DLJ_ABI_SOFTFP=1",
        ),
    ),
    "armv5": TargetProfile(
        arch=("-march=armv5te", "-mtune=arm926ej-s", "-marm"),
        fpu=("-mfloat-abi=soft",),
        marm_def="-D__MARM_ARMV5__",
        elf2e32_fpu="softvfp",
        lj_ver=50,
        lj_hasfpu=0,
        lj_defs=(
            "-DLUAJIT_TARGET=LUAJIT_ARCH_ARM",
            "-DLJ_ARCH_VERSION=50",
            "-DLJ_ARCH_HASFPU=0",
            "-DLJ_ABI_SOFTFP=1",
        ),
    ),
}

GENERATED_FILES = [
    "lj_vm.S",
    "lj_bcdef.h",
    "lj_ffdef.h",
    "lj_libdef.h",
    "lj_recdef.h",
    "lj_folddef.h",
    "luajit.h",
    "jit/vmdef.lua",
]

_INC_ANY_RE = re.compile(r'(#\s*include\s*[<"])([^">]+)([>"])')

_PKG_MAP = {
    "brew": {
        "arm-none-eabi-gcc": "arm-none-eabi-gcc",
        "unshield": "unshield",
        "make": "make",
        "c++": "llvm",
        "openssl": "openssl@3",
        "openssl-dev": "openssl@3",
        "node": "node",
    },
    "apt": {
        "arm-none-eabi-gcc": "gcc-arm-none-eabi",
        "unshield": "unshield",
        "make": "build-essential",
        "c++": "build-essential",
        "openssl": "openssl",
        "openssl-dev": "libssl-dev",
        "node": "nodejs",
    },
}


def run(cmd: list[str], env: dict[str, str] | None = None, cwd: Path | None = None) -> None:
    """Execute a subprocess command and raise on non-zero exit."""
    subprocess.run(cmd, check=True, env=env, cwd=str(cwd) if cwd else None)


def sdk_inc_flags(sdk: Path) -> list[str]:
    """Return the standard S60 SDK include flags for GCCE cross-compilation."""
    return [
        f"-I{sdk / 'include' / 'libc'}",
        f"-I{sdk / 'include'}",
        f"-I{sdk / 'include' / 'variant'}",
        f"-I{sdk / 'include' / 'gcce'}",
    ]


def missing_files(base: Path, rels: Iterable[str]) -> list[str]:
    """Return relative paths under base that do not exist as regular files."""
    return [rel for rel in rels if not (base / rel).is_file()]


def unlink_files(base: Path, rels: Iterable[str]) -> None:
    """Delete relative paths under base if they exist."""
    for rel in rels:
        (base / rel).unlink(missing_ok=True)


def patch_stamp(commit: str, patch_file: Path, extra: str = "") -> str:
    """Compute a cache stamp combining a commit SHA, patch digest, and optional extra text."""
    patch_sha = hashlib.sha256(patch_file.read_bytes()).hexdigest() if patch_file.is_file() else "missing"
    return f"{commit} {patch_sha} {extra}".strip()


def stamp_matches(stamp_file: Path, expected: str) -> bool:
    """Return True if stamp_file exists and its stripped contents equal expected."""
    return stamp_file.is_file() and stamp_file.read_text(encoding="utf-8").strip() == expected


def verify_sha256(path: Path, expected: str) -> None:
    """Verify a file's SHA-256 digest, raising RuntimeError on mismatch."""
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    actual = h.hexdigest()
    if actual != expected:
        raise RuntimeError(f"SHA-256 mismatch for {path.name}: expected {expected}, got {actual}")


def download_file(url: str, dest: Path, sha256: str | None = None) -> None:
    """Atomically download url to dest using curl when available, optionally verifying SHA-256."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    if shutil.which("curl"):
        subprocess.run(["curl", "-fsSL", "-L", url, "-o", str(tmp)], check=True)
    else:
        urllib.request.urlretrieve(url, str(tmp))
    if sha256 is not None:
        try:
            verify_sha256(tmp, sha256)
        except Exception:
            tmp.unlink(missing_ok=True)
            raise
    tmp.replace(dest)


def extract_tar(tar_path: Path, dest: Path) -> None:
    """Extract a .tar.gz or .tar.xz archive safely across Python versions."""
    dest_resolved = dest.resolve()
    with tarfile.open(tar_path, "r:*") as tf:
        if sys.version_info >= (3, 12):
            tf.extractall(path=dest, filter="data")
            return
        for member in tf.getmembers():
            member_path = (dest_resolved / member.name).resolve()
            if not member_path.is_relative_to(dest_resolved):
                raise RuntimeError(f"Unsafe tar member path: {member.name}")
            if member.issym() or member.islnk():
                link_target = (member_path.parent / member.linkname).resolve()
                if not link_target.is_relative_to(dest_resolved):
                    raise RuntimeError(f"Unsafe tar link target: {member.name} -> {member.linkname}")
        tf.extractall(path=dest)


def confirm_local(prompt: str, auto_yes: bool = False) -> bool:
    """Confirm a local download/build into LuaJitPort/build/.

    Default is Yes in an interactive terminal. Non-interactive stdin requires auto_yes=True.
    """
    if auto_yes:
        print(f"[deps] {prompt} (auto-confirmed via --yes)")
        return True
    if not sys.stdin.isatty():
        print(f"[deps] {prompt} (non-interactive stdin; re-run with --yes to confirm)", file=sys.stderr)
        return False
    try:
        ans = input(f"[deps] {prompt} [Y/n]: ").strip().lower()
    except EOFError:
        return False
    return ans in ("", "y", "yes")


def _zig_version_ok(zig: Path) -> bool:
    try:
        r = subprocess.run([str(zig), "version"], capture_output=True, text=True)
    except OSError:
        return False
    return r.returncode == 0 and r.stdout.strip() == ZIG_VERSION


def ensure_zig(auto_yes: bool = False) -> Path:
    """Return a local Zig binary, downloading the pinned archive into build/tools/zig/."""
    env_zig = os.environ.get("ZIG")
    if env_zig:
        candidate = Path(env_zig).expanduser()
        if not candidate.is_file():
            found = shutil.which(env_zig)
            if found:
                candidate = Path(found)
        if candidate.is_file() and _zig_version_ok(candidate):
            return candidate
        sys.exit(
            f"[deps] ZIG={env_zig!r} is not Zig {ZIG_VERSION}. "
            f"Unset ZIG or point it to Zig {ZIG_VERSION}."
        )

    path_zig = shutil.which("zig")
    if path_zig:
        candidate = Path(path_zig)
        if _zig_version_ok(candidate):
            return candidate
        print(
            f"[deps] ignoring Zig at {path_zig} (need version {ZIG_VERSION})",
            file=sys.stderr,
        )

    machine = platform.machine().lower()
    machine = {"amd64": "x86_64"}.get(machine, machine)
    platform_key = (platform.system(), machine)
    info = ZIG_PLATFORMS.get(platform_key)
    if not info:
        supported = ", ".join(f"{os_name}/{arch}" for os_name, arch in ZIG_PLATFORMS)
        sys.exit(
            f"[deps] Zig auto-download is not available for {platform_key[0]}/{platform_key[1]}. "
            f"Install Zig {ZIG_VERSION} and set ZIG=/path/to/zig (supported: {supported})."
        )
    plat_name, sha256 = info
    zig_root = PROJECT / "build" / "tools" / "zig"
    zig_root.mkdir(parents=True, exist_ok=True)
    managed_root = zig_root / f"zig-{plat_name}-{ZIG_VERSION}"
    managed = managed_root / "zig"
    if managed.is_file() and _zig_version_ok(managed):
        return managed

    archive = zig_root / f"zig-{plat_name}-{ZIG_VERSION}.tar.xz"
    url = f"https://ziglang.org/download/{ZIG_VERSION}/zig-{plat_name}-{ZIG_VERSION}.tar.xz"
    if archive.is_file():
        verify_sha256(archive, sha256)
    else:
        if not confirm_local(
            f"Download Zig {ZIG_VERSION} ({plat_name}, ~50 MB) into {zig_root}?",
            auto_yes=auto_yes,
        ):
            sys.exit("[deps] Aborted by user.")
        print(f"[deps] downloading Zig {ZIG_VERSION} ({plat_name}) ...")
        download_file(url, archive, sha256=sha256)

    print(f"[deps] extracting Zig {ZIG_VERSION} into {managed_root} ...")
    with tempfile.TemporaryDirectory(prefix=".zig-extract.", dir=zig_root) as tmp:
        tmp_path = Path(tmp)
        extract_tar(archive, tmp_path)
        extracted = tmp_path / f"zig-{plat_name}-{ZIG_VERSION}"
        if not (extracted / "zig").is_file():
            candidates = [p for p in tmp_path.iterdir() if p.is_dir() and (p / "zig").is_file()]
            if len(candidates) != 1:
                sys.exit(f"[deps] unexpected Zig archive layout in {archive}")
            extracted = candidates[0]
        if managed_root.exists():
            shutil.rmtree(managed_root)
        shutil.move(str(extracted), str(managed_root))
    archive.unlink(missing_ok=True)
    managed.chmod(managed.stat().st_mode | 0o111)
    if not _zig_version_ok(managed):
        sys.exit(f"[deps] extracted Zig binary is not usable: {managed}")
    return managed


def find_openssl_prefix() -> Path | None:
    """Locate OpenSSL headers and libcrypto on macOS or Linux."""
    candidates = (
        Path("/opt/homebrew/opt/openssl"),
        Path("/opt/homebrew/opt/openssl@3"),
        Path("/usr/local/opt/openssl"),
        Path("/usr/local/opt/openssl@3"),
        Path("/opt/homebrew"),
        Path("/usr/local"),
        Path("/usr"),
    )
    lib_rels = (
        "lib/libcrypto.dylib",
        "lib/libcrypto.so",
        "lib/x86_64-linux-gnu/libcrypto.so",
        "lib/aarch64-linux-gnu/libcrypto.so",
    )
    for c in candidates:
        if (c / "include/openssl/x509.h").exists() and any((c / rel).exists() for rel in lib_rels):
            return c
    return None


def _has_system_tool(name: str) -> bool:
    if name == "openssl-dev":
        return find_openssl_prefix() is not None
    if name == "c++":
        return bool(shutil.which("c++") or shutil.which("clang++") or shutil.which("g++"))
    return shutil.which(name) is not None


def _install_command(missing: list[str]) -> list[str]:
    if sys.platform == "darwin" and shutil.which("brew"):
        pkgs = list(dict.fromkeys(_PKG_MAP["brew"].get(t, t) for t in missing))
        return ["brew", "install", *pkgs]
    if sys.platform.startswith("linux") and shutil.which("apt-get"):
        pkgs = list(dict.fromkeys(_PKG_MAP["apt"].get(t, t) for t in missing))
        prefix = ["sudo"] if shutil.which("sudo") else []
        return [*prefix, "apt-get", "install", "-y", *pkgs]
    return []


def ensure_system_tools(tools: list[str], reason: str) -> None:
    """Verify required system-wide tools are installed.

    Never installs system-wide packages; prints install instructions and exits.
    """
    missing = [t for t in tools if not _has_system_tool(t)]
    if not missing:
        return

    cmd = _install_command(missing)
    print(f"[deps] Missing system-wide tool(s) for {reason}: {', '.join(missing)}", file=sys.stderr)
    if cmd:
        print(f"[deps] Install them with: {' '.join(cmd)}", file=sys.stderr)
    else:
        brew_pkgs = list(dict.fromkeys(_PKG_MAP["brew"].get(t, t) for t in missing))
        apt_pkgs = list(dict.fromkeys(_PKG_MAP["apt"].get(t, t) for t in missing))
        print(f"[deps]   macOS (Homebrew):     brew install {' '.join(brew_pkgs)}", file=sys.stderr)
        print(f"[deps]   Debian/Ubuntu (apt):  sudo apt-get install -y {' '.join(apt_pkgs)}", file=sys.stderr)

    sys.exit(f"[deps] Aborting: install {', '.join(missing)} and re-run.")


def fix_sdk_headers(sdk_path: Path) -> None:
    """Normalize backslash and case-mismatched #include paths in S60 SDK headers."""
    inc_dir = sdk_path / "include"
    if not inc_dir.is_dir():
        return

    # Index relative paths (lowercase -> actual) for Linux case-sensitive filesystems.
    rel_map: dict[str, str] = {}
    headers: list[Path] = []
    for p in inc_dir.rglob("*"):
        if not p.is_file():
            continue
        rel = p.relative_to(inc_dir).as_posix()
        rel_map[rel.lower()] = rel
        if p.suffix.lower() in (".h", ".hrh", ".rh", ".inl", ".hpp"):
            headers.append(p)

    patched = 0
    for p in headers:
        text = p.read_text(encoding="latin-1")
        parent_rel = p.parent.relative_to(inc_dir).as_posix()

        def _fix_inc(m: re.Match[str]) -> str:
            path = m.group(2).replace("\\", "/")
            if path.startswith("./"):
                path = path[2:]
            actual = rel_map.get(path.lower())
            if actual and actual != path:
                return m.group(1) + actual + m.group(3)
            if parent_rel != "." and "/" not in path:
                # Relative include in the same subdirectory
                sub_key = f"{parent_rel}/{path}".lower()
                sub_actual = rel_map.get(sub_key)
                if sub_actual:
                    base_name = sub_actual.rsplit("/", 1)[-1]
                    if base_name != path:
                        return m.group(1) + base_name + m.group(3)
            return m.group(1) + path + m.group(3)

        fixed = _INC_ANY_RE.sub(_fix_inc, text)
        if fixed != text:
            p.write_text(fixed, encoding="latin-1")
            patched += 1
    if patched:
        print(f"[deps] Normalized includes (slashes/case) in {patched} SDK header(s)")

    # On case-sensitive filesystems (Linux), elf2e32 looks up DSOs by uppercase
    # SONAME (e.g. APPARC{000a0000}.dso) while the SDK stores lowercase names.
    lib_dir = sdk_path / "release" / "armv5" / "lib"
    if lib_dir.is_dir():
        linked = 0
        for p in list(lib_dir.iterdir()):
            if not p.is_file() or p.suffix.lower() != ".dso":
                continue
            stem = p.stem
            if "{" in stem:
                head, tail = stem.split("{", 1)
                upper_stem = head.upper() + "{" + tail.lower()
            else:
                upper_stem = stem.upper()
            upper_name = upper_stem + p.suffix.lower()
            target = lib_dir / upper_name
            if not target.exists():
                target.symlink_to(p.name)
                linked += 1
        if linked:
            print(f"[deps] Added {linked} uppercase DSO symlink(s) for case-sensitive FS")


def _find_subpath_ci(base: Path, parts: tuple[str, ...]) -> Path | None:
    cur = base
    for part in parts:
        target = part.lower()
        nxt = next((p for p in cur.iterdir() if p.is_dir() and p.name.lower() == target), None)
        if nxt is None:
            return None
        cur = nxt
    return cur


def ensure_sdk(sdk_arg: str | None, require_libs: bool = False, auto_yes: bool = False) -> Path:
    """Resolve the S60 3rd Edition FP1 SDK, auto-downloading into build/s60_sdk/ if omitted."""
    if sdk_arg:
        sdk = Path(sdk_arg).resolve()
        if not (sdk / "include").is_dir():
            sys.exit(f"[deps] invalid S60 SDK path (missing {sdk / 'include'})")
        if require_libs and not (sdk / "release" / "armv5" / "lib").is_dir():
            sys.exit(f"[deps] invalid S60 SDK path (missing {sdk / 'release' / 'armv5' / 'lib'})")
        return sdk

    sdk = DEFAULT_SDK
    has_inc = (sdk / "include").is_dir()
    has_libs = (sdk / "release" / "armv5" / "lib").is_dir()
    if has_inc and (not require_libs or has_libs):
        return sdk

    if not confirm_local(
        f"Download S60 3rd Edition FP1 SDK (~355 MB from Archive.org) into {sdk}?",
        auto_yes=auto_yes,
    ):
        sys.exit("[deps] Aborted. Pass --sdk /path/to/Epoc32 or set SYMBIAN_SDK to use an existing SDK.")

    ensure_system_tools(["unshield"], "extracting S60 SDK .cab archives")

    sdk_root = PROJECT / "build" / "s60_sdk"
    sdk_root.mkdir(parents=True, exist_ok=True)
    zip_path = sdk_root / "S60_3rd_sdk_fp1.zip"

    if not zip_path.is_file():
        print(f"[deps] Downloading S60 3rd Edition FP1 SDK from {SDK_URL} ...")
        download_file(SDK_URL, zip_path)

    print("[deps] Extracting S60 SDK cabinets ...")
    with tempfile.TemporaryDirectory(prefix=".sdk-extract.", dir=sdk_root) as tmp:
        tmp_path = Path(tmp)
        cab_dir = tmp_path / "cab"
        unpacked = tmp_path / "unpacked"
        cab_dir.mkdir()
        unpacked.mkdir()

        with zipfile.ZipFile(zip_path) as zf:
            for info in zf.infolist():
                if info.is_dir():
                    continue
                low = info.filename.lower()
                if low.endswith(".cab") or low.endswith(".hdr"):
                    out_file = cab_dir / Path(info.filename).name
                    with zf.open(info) as src, out_file.open("wb") as dst:
                        shutil.copyfileobj(src, dst)

        data1 = next((p for p in cab_dir.iterdir() if p.name.lower() == "data1.cab"), None)
        if not data1:
            sys.exit(f"[deps] data1.cab not found inside {zip_path}")

        subprocess.run(["unshield", "-d", str(unpacked), "x", str(data1)], check=True)

        sdk.mkdir(parents=True, exist_ok=True)
        epoc_dirs = [d for d in sorted(unpacked.rglob("*")) if d.is_dir() and d.name.lower() == "epoc32"]
        if not epoc_dirs:
            sys.exit(f"[deps] No Epoc32 directory found after extracting {zip_path}")
        keep_subpaths = (
            ("include",),
            ("release", "armv5", "lib"),
            ("release", "armv5", "urel"),
        )
        for d in epoc_dirs:
            for parts in keep_subpaths:
                src_sub = _find_subpath_ci(d, parts)
                if src_sub is not None:
                    shutil.copytree(src_sub, sdk / Path(*parts), dirs_exist_ok=True)

    fix_sdk_headers(sdk)

    if not (sdk / "include" / "e32std.h").is_file() or not (sdk / "release" / "armv5" / "lib" / "euser.dso").is_file():
        sys.exit(f"[deps] S60 SDK extraction incomplete at {sdk}")

    zip_path.unlink(missing_ok=True)
    print(f"[deps] S60 SDK ready: {sdk}")
    return sdk
