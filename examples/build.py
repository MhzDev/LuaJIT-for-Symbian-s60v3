#!/usr/bin/env python3
"""Build standalone LuaJIT S60v3 example, capability test & microbenchmark app.

Automatically builds libluajit.a and downloads/builds Symbian packaging tools
(elf2e32, rcomp, makesis, signsis) into LuaJitPort/build/tools/ when missing.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from dataclasses import dataclass
from pathlib import Path

EXAMPLES_DIR = Path(__file__).resolve().parent
COMMON_DIR = EXAMPLES_DIR / "common"
TEST_APP_DIR = EXAMPLES_DIR / "test"
REPL_APP_DIR = EXAMPLES_DIR / "repl"
MINIMAL_APP_DIR = EXAMPLES_DIR / "minimal"
LUAJIT_ROOT = EXAMPLES_DIR.parent
sys.path.insert(0, str(LUAJIT_ROOT))
import deps  # noqa: E402
from deps import SYM_DEFS, TARGETS, TargetProfile, download_file, extract_tar, find_openssl_prefix, run, sdk_inc_flags  # noqa: E402

ELF2E32_COMMIT = "6a1d311f54098d2e41e43c2117bfbfe08ba00f11"
ELF2E32_URL = f"https://github.com/fedor4ever/elf2e32_next/archive/{ELF2E32_COMMIT}.tar.gz"
ELF2E32_SHA256 = "4faea0b43a034d6e5a5d2bedd27f4b77d4ba2c384e4f80dbea3c47f2d4207eab"
GNUPOC_URL = "https://www.martin.st/symbian/gnupoc-package-1.22.tar.gz"
GNUPOC_SHA256 = "32c9e88eeeff53a5baf02f208e03ab9c42dc28e68991d761059807a28f8058ec"
GNUPOC_FALLBACK_COMMIT = "d3ddaf58c734ad3ab34dc60a012f9d4768a9ed3e"
GNUPOC_FALLBACK_URL = f"https://github.com/mstorsjo/gnupoc-package/archive/{GNUPOC_FALLBACK_COMMIT}.tar.gz"
GNUPOC_FALLBACK_SHA256 = "8d057b9e03c72431d9a846bd14ec0ce8fa92fb7172679e8ac256b2647f4ce3a6"

LINK_DSOS = [
    "euser.dso",
    "efsrv.dso",
    "drtaeabi.dso",
    "ws32.dso",
    "cone.dso",
    "eikcore.dso",
    "apparc.dso",
    "avkon.dso",
    "hal.dso",
    "estlib.dso",
    "gdi.dso",
    "fbscli.dso",
]


def fix_e32_exe_header(exe_path: Path) -> None:
    """Fix two elf2e32_next header quirks rejected by real Symbian 9.2 hardware.

    1. Clear KImageNoCallEntryPoint (0x00000002) on EXE images.
    2. Use KImageHdr_ExpD_NoHoles (0x00) instead of FullBitmap (0x01) when
       iExportDirCount == 0 and iExportDescSize == 0.
    """
    data = bytearray(exe_path.read_bytes())
    if len(data) < 0x9c or data[0x10:0x14] != b"EPOC":
        raise RuntimeError(f"Not a valid E32 image: {exe_path}")
    flags = struct.unpack_from("<I", data, 0x2c)[0]
    flags &= ~0x00000002
    struct.pack_into("<I", data, 0x2c, flags)
    exp_cnt = struct.unpack_from("<I", data, 0x5c)[0]
    code_off = struct.unpack_from("<I", data, 0x64)[0]
    exp_sz = struct.unpack_from("<H", data, 0x98)[0]
    exp_ty = data[0x9a]
    if exp_cnt == 0 and exp_sz == 0 and exp_ty != 0:
        data[0x9a] = 0
    struct.pack_into("<I", data, 0x14, 0xc90fdaa2)
    crc = zlib.crc32(data[:code_off], 0xFFFFFFFF) ^ 0xFFFFFFFF
    struct.pack_into("<I", data, 0x14, crc)
    exe_path.write_bytes(data)


def _is_exec(p: Path | None) -> bool:
    return p is not None and p.is_file() and os.access(p, os.X_OK)


def find_tool(env_name: str, candidates: list[Path], path_name: str) -> str | None:
    env_val = os.environ.get(env_name)
    if env_val and _is_exec(Path(env_val)):
        return env_val
    for cand in candidates:
        if _is_exec(cand):
            return str(cand)
    return shutil.which(path_name)


def apply_replacements(path: Path, pairs: list[tuple[str, str]], guard: str | None = None) -> None:
    if not path.is_file():
        return
    txt = path.read_text(errors="replace")
    if guard is not None and guard in txt:
        return
    updated = txt
    for old, new in pairs:
        updated = updated.replace(old, new)
    if updated != txt:
        path.write_text(updated)


ELF2E32_PATCHES: dict[str, list[tuple[str | None, list[tuple[str, str]]]]] = {
    "e32info.cpp": [(None, [
        ("(char*)depOffset - iHdr->iCodeOffset", "(size_t)depOffset - iHdr->iCodeOffset"),
        ("(char*)depOffset - iHdr1->iCodeOffset", "(size_t)depOffset - iHdr1->iCodeOffset"),
        ("LINE_MAX", "DUMP_LINE_MAX"),
    ])],
    "import_section.cpp": [(None, [
        ("s.assign((const char*)p->GetBufferedImage(), (size_t)p->GetFileSize());",
         "const_cast<E32SectionUnit&>(s).assign(p->GetBufferedImage(), p->GetBufferedImage() + p->GetFileSize());"),
        ("s.assign(p->GetBufferedImage(), p->GetBufferedImage() + p->GetFileSize());",
         "const_cast<E32SectionUnit&>(s).assign(p->GetBufferedImage(), p->GetBufferedImage() + p->GetFileSize());"),
    ])],
    "../lib/getopt/getopt.cpp": [(None, [
        ("NeedRawArg((OptionsType::Flag)optptr->flag)", "NeedRawArg((Flags::Flags)optptr->flag)"),
        ("NeedRawArg(optptr->flag)", "NeedRawArg((Flags::Flags)optptr->flag)"),
    ])],
    "../lib/elf/elfparser.cpp": [
        ("va2off", [
            ("Elf32_Dyn* aDyn = ELF_ENTRY_PTR(Elf32_Dyn, iElfHeader, iDynSegmentHdr->p_offset);",
             "Elf32_Dyn* aDyn = ELF_ENTRY_PTR(Elf32_Dyn, iElfHeader, iDynSegmentHdr->p_offset);\n"
             "    auto va2off = [&](uint32_t va) -> uint32_t {\n"
             "        for (uint32_t pi = 0; pi < iElfHeader->e_phnum; ++pi) {\n"
             "            const Elf32_Phdr &ph = iProgHeader[pi];\n"
             "            if (ph.p_type == PT_LOAD && va >= ph.p_vaddr && va < ph.p_vaddr + ph.p_filesz)\n"
             "                return va - ph.p_vaddr + ph.p_offset;\n"
             "        }\n"
             "        return va;\n"
             "    };"),
            ("iHashTbl = ELF_ENTRY_PTR(Elf32_HashTable, iElfHeader, aDyn[i].d_val);",
             "iHashTbl = ELF_ENTRY_PTR(Elf32_HashTable, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iStringTable = ELF_ENTRY_PTR(char, iElfHeader, aDyn[i].d_val);",
             "iStringTable = ELF_ENTRY_PTR(char, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iElfDynSym = ELF_ENTRY_PTR(Elf32_Sym, iElfHeader, aDyn[i].d_val);",
             "iElfDynSym = ELF_ENTRY_PTR(Elf32_Sym, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iJmpRelOffset = aDyn[i].d_val;", "iJmpRelOffset = va2off(aDyn[i].d_val);"),
            ("iRel.rel = ELF_ENTRY_PTR(Elf32_Rel, iElfHeader, aDyn[i].d_val);",
             "iRel.rel = ELF_ENTRY_PTR(Elf32_Rel, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iRela.rela = ELF_ENTRY_PTR(Elf32_Rela, iElfHeader, aDyn[i].d_val);",
             "iRela.rela = ELF_ENTRY_PTR(Elf32_Rela, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iVersionTbl = ELF_ENTRY_PTR(Elf32_Half, iElfHeader, aDyn[i].d_val);",
             "iVersionTbl = ELF_ENTRY_PTR(Elf32_Half, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iVersionDef = ELF_ENTRY_PTR(Elf32_Verdef, iElfHeader, aDyn[i].d_val);",
             "iVersionDef = ELF_ENTRY_PTR(Elf32_Verdef, iElfHeader, va2off(aDyn[i].d_val));"),
            ("iVersionNeed = ELF_ENTRY_PTR(Elf32_Verneed, iElfHeader, aDyn[i].d_val);",
             "iVersionNeed = ELF_ENTRY_PTR(Elf32_Verneed, iElfHeader, va2off(aDyn[i].d_val));"),
        ]),
        ("case DT_PLTRELSZ:", [
            ("uint32_t iJmpRelOffset = 0, iPltRelType = 0;",
             "uint32_t iJmpRelOffset = 0, iPltRelType = 0, iPltRelSize = 0;"),
            ("case DT_PLTREL:\n            aPltRelTypeSeen = true;\n            iPltRelType = aDyn[i].d_val;\n\t\t\tbreak;",
             "case DT_PLTREL:\n            aPltRelTypeSeen = true;\n            iPltRelType = aDyn[i].d_val;\n\t\t\tbreak;\n\t\tcase DT_PLTRELSZ:\n\t\t\tiPltRelSize = aDyn[i].d_val;\n\t\t\tbreak;"),
            ("iPltRel.rel = ELF_ENTRY_PTR(Elf32_Rel, iElfHeader, iJmpRelOffset);",
             "iPltRel.rel = ELF_ENTRY_PTR(Elf32_Rel, iElfHeader, iJmpRelOffset);\n\t\t\tiPltRel.size = iPltRelSize;"),
            ("iPltRela.rela = ELF_ENTRY_PTR(Elf32_Rela, iElfHeader, iJmpRelOffset);",
             "iPltRela.rela = ELF_ENTRY_PTR(Elf32_Rela, iElfHeader, iJmpRelOffset);\n\t\t\tiPltRela.size = iPltRelSize;"),
        ]),
    ],
    "relocsprocessor.cpp": [
        ("aDef->vd_ndx >= iVerInfo.size()", [
            ("iVerInfo[aDef->vd_ndx].iLinkAs = aLinkAs;",
             "if (aDef->vd_ndx >= iVerInfo.size()) iVerInfo.resize(aDef->vd_ndx + 1);\n\t\tiVerInfo[aDef->vd_ndx].iLinkAs = aLinkAs;"),
        ]),
        ("aNaux->vna_other >= iVerInfo.size()", [
            ("iVerInfo[aNaux->vna_other].iLinkAs = aLinkAs;",
             "if (aNaux->vna_other >= iVerInfo.size()) iVerInfo.resize(aNaux->vna_other + 1);\n\t\tiVerInfo[aNaux->vna_other].iLinkAs = aLinkAs;"),
        ]),
        ("aType == R_ARM_JUMP_SLOT", [
            ("tmp.r_addend = iElf->Addend(elfRel);",
             "tmp.r_addend = (aType == R_ARM_JUMP_SLOT) ? 0 : iElf->Addend(elfRel);"),
        ]),
    ],
}


def _build_elf2e32_bin(tools_dir: Path) -> str:
    bin_dir = tools_dir / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    out_bin = bin_dir / "elf2e32"

    with tempfile.TemporaryDirectory(prefix=".elf2e32-build.", dir=tools_dir) as tmp:
        tmp_path = Path(tmp)
        tar_path = tmp_path / "elf2e32_next.tar.gz"
        print(f"[build_example] Downloading elf2e32_next from {ELF2E32_URL} ...")
        download_file(ELF2E32_URL, tar_path, sha256=ELF2E32_SHA256)
        extract_tar(tar_path, tmp_path)

        src = next(
            (d for d in tmp_path.iterdir() if d.is_dir() and ((d / "src").is_dir() or (d / "source").is_dir())),
            None,
        )
        if src is None:
            raise RuntimeError(f"Unexpected elf2e32_next archive layout in {tar_path}")

        src_dir = (src / "src") if (src / "src").is_dir() else (src / "source")
        print(f"[build_example] Building elf2e32 directly from {src_dir.name}/*.cpp...")
        cxx = shutil.which("clang++") or shutil.which("g++") or "c++"
        srcs = sorted(str(p) for p in src_dir.glob("*.cpp"))
        inc_args = [f"-I{src / 'include'}", f"-I{src_dir}"]
        for d in (src / "include", src / "lib"):
            if d.is_dir():
                inc_args.append(f"-I{d}")
                for sub in d.iterdir():
                    if sub.is_dir():
                        inc_args.append(f"-I{sub}")
        abv = src_dir / "artifact_build_validator.cpp"
        if abv.is_file():
            txt = abv.read_text(errors="replace")
            if "#include <sstream>" not in txt:
                abv.write_text("#include <sstream>\n" + txt)
        for rel_path, groups in ELF2E32_PATCHES.items():
            patch_target = (src_dir / rel_path).resolve()
            for guard, pairs in groups:
                apply_replacements(patch_target, pairs, guard=guard)
        elf_hash_shim = COMMON_DIR / "elf_hash_shim.cpp"
        extra_srcs = sorted(str(p) for p in (src / "lib").rglob("*.cpp")) if (src / "lib").is_dir() else []
        run([cxx, "-std=c++14", "-O2", "-D__LINUX__", "-include", "cstdint", "-Wno-deprecated-declarations", *inc_args, *srcs, *extra_srcs, str(elf_hash_shim), "-o", str(out_bin)])

    out_bin.chmod(0o755)
    return str(out_bin)


def _install_bin(src_bin: Path, bin_dir: Path, name: str) -> str:
    dst = bin_dir / name
    shutil.copy2(src_bin, dst)
    dst.chmod(0o755)
    return str(dst)


def _build_gnupoc_bins(tools_dir: Path, need_rcomp: bool, need_makesis: bool, need_signsis: bool) -> dict[str, str]:
    bin_dir = tools_dir / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    built: dict[str, str] = {}

    with tempfile.TemporaryDirectory(prefix=".gnupoc-build.", dir=tools_dir) as tmp:
        tmp_path = Path(tmp)
        tar_path = tmp_path / "gnupoc-package.tar.gz"
        print(f"[build_example] Downloading {GNUPOC_URL} ...")
        try:
            download_file(GNUPOC_URL, tar_path, sha256=GNUPOC_SHA256)
        except (OSError, RuntimeError, subprocess.SubprocessError):
            print(f"[build_example] Primary download failed; trying {GNUPOC_FALLBACK_URL} ...")
            download_file(GNUPOC_FALLBACK_URL, tar_path, sha256=GNUPOC_FALLBACK_SHA256)

        print("[build_example] Extracting gnupoc-package...")
        extract_tar(tar_path, tmp_path)

        gnupoc_src = next(
            (d for d in tmp_path.iterdir() if d.is_dir() and (d / "tools" / "rcomp-7.0.1" / "src").is_dir()),
            None,
        )
        if gnupoc_src is None:
            raise RuntimeError(f"Unexpected gnupoc archive layout in {tar_path}")

        if need_rcomp:
            rcomp_dir = gnupoc_src / "tools" / "rcomp-7.0.1" / "src"
            apply_replacements(rcomp_dir / "Makefile", [("-gstabs+", "-g")])
            print("[build_example] Building rcomp...")
            run(["make"], cwd=rcomp_dir)
            built["rcomp"] = _install_bin(rcomp_dir / "rcomp", bin_dir, "rcomp")

        if need_makesis or need_signsis:
            ms_dir = gnupoc_src / "tools" / "makesis-4" / "src"
            apply_replacements(ms_dir / "Makefile", [("-gstabs+", "-g")])
            patch_gnupoc_openssl3(ms_dir)
            for name, needed in (("makesis", need_makesis), ("signsis", need_signsis)):
                if needed:
                    src_bin = Path(build_makesis_tool(ms_dir, name))
                    built[name] = _install_bin(src_bin, bin_dir, name)

    return built


def patch_gnupoc_openssl3(ms_dir: Path) -> None:
    apply_replacements(ms_dir / "signutils.cpp", [
        ("if (key->type == EVP_PKEY_DSA || key->type == EVP_PKEY_DSA1 || key->type == EVP_PKEY_DSA2 || key->type == EVP_PKEY_DSA3 || key->type == EVP_PKEY_DSA4)",
         "if (EVP_PKEY_base_id(key) == EVP_PKEY_DSA)"),
        ("\tEVP_MD_CTX ctx, verify;\n\tEVP_MD_CTX_init(&ctx);\n\tEVP_MD_CTX_init(&verify);",
         "\tEVP_MD_CTX *ctx = EVP_MD_CTX_new();\n\tEVP_MD_CTX *verify = EVP_MD_CTX_new();"),
        ("&ctx", "ctx"),
        ("&verify", "verify"),
        ("EVP_MD_CTX_cleanup(ctx)", "EVP_MD_CTX_free(ctx)"),
        ("EVP_MD_CTX_cleanup(verify)", "EVP_MD_CTX_free(verify)"),
        ("EVP_dss1()", "EVP_sha1()"),
        ("\t\t\tint func = ERR_GET_FUNC(err);\n", ""),
        ("func == PEM_F_PEM_READ_BIO && ", ""),
        ("func == ASN1_F_ASN1_GET_OBJECT && ", ""),
        ("\t\tX509_OBJECT obj;\n\t\tobj.type = X509_LU_X509;\n\t\tobj.data.x509 = cert;\n\t\tX509_OBJECT_free_contents(&obj);",
         "\t\tX509_free(cert);"),
        ("\tERR_remove_state(0);", "\t/* ERR_remove_state(0): removed in OpenSSL 3+ */"),
    ])
    apply_replacements(ms_dir / "signsis.cpp", [
        ("\t\t\t\tX509_OBJECT obj;\n\t\t\t\tobj.type = X509_LU_X509;\n\t\t\t\tobj.data.x509 = cert;\n\t\t\t\tX509_OBJECT_free_contents(&obj);",
         "\t\t\t\tX509_free(cert);"),
    ])


def build_makesis_tool(ms_dir: Path, target: str) -> str:
    prefix = find_openssl_prefix()
    cflags = "-Wall -O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -I../include -Wno-deprecated-declarations -Wno-c++11-narrowing"
    ldflags = ""
    if prefix:
        cflags += f" -I{prefix / 'include'}"
        ldflags = f"-L{prefix / 'lib'}"
    print(f"[build_example] Building {target}...")
    run(["make", target, f"CFLAGS={cflags}", f"LDFLAGS={ldflags}"], cwd=ms_dir)
    return str(ms_dir / target)


def ensure_uidcrc(tools_dir: Path) -> Path:
    bin_dir = tools_dir / "bin"
    uidcrc = bin_dir / "uidcrc"
    if not uidcrc.is_file():
        bin_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(COMMON_DIR / "uidcrc.py", uidcrc)
        uidcrc.chmod(0o755)
    return uidcrc


def ensure_tools(tools_dir: Path, need_sign: bool, auto_yes: bool = False) -> dict[str, str | None]:
    tc_env = os.environ.get("SYMBIAN_TOOLCHAIN")
    toolchain = Path(tc_env) if tc_env else None
    bin_dir = tools_dir / "bin"

    e2e_cands = [bin_dir / "elf2e32", tools_dir / "elf2e32" / "build" / "elf2e32"]
    rcomp_cands = [bin_dir / "rcomp", tools_dir / "gnupoc-package-1.22" / "tools" / "rcomp-7.0.1" / "src" / "rcomp"]
    ms_cands = [bin_dir / "makesis", tools_dir / "gnupoc-package-1.22" / "tools" / "makesis-4" / "src" / "makesis"]
    ss_cands = [
        bin_dir / "signsis",
        tools_dir / "gnupoc-package-1.22" / "tools" / "makesis-4" / "src" / "signsis",
        tools_dir / "sign_tools" / "signsis",
    ]
    if toolchain is not None:
        e2e_cands.insert(0, toolchain / "elf2e32" / "build" / "elf2e32")
        rcomp_cands.insert(0, toolchain / "gnupoc-package-1.22" / "tools" / "rcomp-7.0.1" / "src" / "rcomp")
        ms_cands.insert(0, toolchain / "gnupoc-package-1.22" / "tools" / "makesis-4" / "src" / "makesis")
        ss_cands.insert(0, toolchain / "gnupoc-package-1.22" / "tools" / "makesis-4" / "src" / "signsis")

    elf2e32 = find_tool("ELF2E32", e2e_cands, "elf2e32")
    rcomp = find_tool("RCOMP", rcomp_cands, "rcomp")
    makesis = find_tool("MAKESIS", ms_cands, "makesis")
    signsis = find_tool("SIGNSIS", ss_cands, "signsis") if need_sign else None

    missing_local = [
        name for name, path in (
            ("elf2e32", elf2e32),
            ("rcomp", rcomp),
            ("makesis", makesis),
            ("signsis", signsis if need_sign else "skip"),
        ) if not path
    ]

    if missing_local:
        if not deps.confirm_local(
            f"Download and build Symbian packaging tool(s) ({', '.join(missing_local)}) into {bin_dir}?",
            auto_yes=auto_yes,
        ):
            sys.exit("[build_example] Aborted by user (use --elf-only to skip packaging).")
        need_gnupoc = not rcomp or not makesis or (need_sign and not signsis)
        need_ssl_dev = not makesis or (need_sign and not signsis)
        need_cert_gen = need_sign and not ((tools_dir / "dev.cer").is_file() and (tools_dir / "dev.key").is_file())
        host_needed = [
            tool for tool, req in (
                ("c++", True),
                ("make", need_gnupoc),
                ("openssl-dev", need_ssl_dev),
                ("openssl", need_cert_gen),
            ) if req
        ]
        deps.ensure_system_tools(host_needed, f"building {', '.join(missing_local)}")

    if not elf2e32:
        elf2e32 = _build_elf2e32_bin(tools_dir)

    if not rcomp or not makesis or (need_sign and not signsis):
        built = _build_gnupoc_bins(
            tools_dir,
            need_rcomp=not rcomp,
            need_makesis=not makesis,
            need_signsis=need_sign and not signsis,
        )
        rcomp = rcomp or built.get("rcomp")
        makesis = makesis or built.get("makesis")
        signsis = signsis or built.get("signsis")

    return {"elf2e32": elf2e32, "rcomp": rcomp, "makesis": makesis, "signsis": signsis}


def ensure_dev_cert(tools_dir: Path) -> tuple[Path, Path]:
    cert = tools_dir / "dev.cer"
    key = tools_dir / "dev.key"
    if not (cert.is_file() and key.is_file()):
        tools_dir.mkdir(parents=True, exist_ok=True)
        print("[build_example] Generating self-signed dev cert...")
        run([
            "openssl", "req", "-new", "-x509", "-nodes", "-sha1",
            "-days", "3650", "-newkey", "rsa:2048",
            "-keyout", str(key), "-out", str(cert),
            "-subj", "/CN=LuaJitS60v3 self-signed/",
            "-addext", "basicConstraints=critical,CA:FALSE",
            "-addext", "keyUsage=critical,digitalSignature",
            "-addext", "extendedKeyUsage=codeSigning",
        ])
    return cert, key


def generate_bc_probe(out_dir: Path) -> Path | None:
    precompile = LUAJIT_ROOT / "precompile_lua.py"
    if not precompile.is_file():
        print("[build_example] Precompiled bc_probe.ljbc skipped (precompile unavailable).")
        return None
    out_bc = out_dir / "bc_probe.ljbc"
    try:
        with tempfile.TemporaryDirectory(prefix=".bc-probe.", dir=out_dir) as tmp:
            tmp_path = Path(tmp)
            assets_dir = tmp_path / "in"
            bc_dir = tmp_path / "out"
            assets_dir.mkdir()
            (assets_dir / "bc_probe.lua").write_text("return 6 * 7\n", encoding="utf-8")
            res = subprocess.run(
                [sys.executable, str(precompile), "--assets", str(assets_dir), "--out", str(bc_dir)],
                capture_output=True,
                text=True,
                timeout=120,
            )
            compiled = bc_dir / "bc_probe.lua"
            if res.returncode == 0 and compiled.is_file():
                shutil.copy2(compiled, out_bc)
                print(f"[build_example] Built precompiled {out_bc.name} ({out_bc.stat().st_size} bytes)")
                return out_bc
    except (OSError, subprocess.SubprocessError):
        pass
    return None


@dataclass(frozen=True)
class AppSpec:
    dir: Path
    base: str
    title: str
    uid_arg: str
    macro: str
    has_tests: bool = False
    package: bool = True
    data_files: tuple[str, ...] = ()


APP_SPECS: dict[str, AppSpec] = {
    "repl": AppSpec(
        dir=REPL_APP_DIR,
        base="luajit_repl",
        title="LuaJIT REPL",
        uid_arg="repl_uid",
        macro="LJREPL",
        data_files=("demo.lua",),
    ),
    "minimal": AppSpec(
        dir=MINIMAL_APP_DIR,
        base="luajit_minimal",
        title="LuaJIT Minimal",
        uid_arg="uid",
        macro="LJMIN",
        package=False,
    ),
    "test": AppSpec(
        dir=TEST_APP_DIR,
        base="luajit_test",
        title="LuaJIT Test",
        uid_arg="uid",
        macro="LJTEST",
        has_tests=True,
        data_files=("main.lua", "helper_mod.lua"),
    ),
}


def compile_rss(
    rcomp: str,
    rcomp_env: dict[str, str],
    rss_path: Path,
    out_dir: Path,
    sdk: Path,
    stem: str,
    emit_header: bool = False,
) -> Path:
    rpp = out_dir / f"{stem}.rpp"
    rsc = out_dir / f"{stem}.rsc"
    rpp_data = subprocess.check_output([
        "arm-none-eabi-cpp", "-C",
        f"-I{out_dir}", f"-I{sdk / 'include'}", f"-I{sdk / 'include' / 'variant'}",
        "-D_UNICODE", "-DLANGUAGE_SC",
        str(rss_path),
    ])
    rpp.write_bytes(rpp_data)
    cmd = [rcomp, "-u"]
    if emit_header:
        cmd.append(f"-h{out_dir / f'{stem}.rsg'}")
    cmd.extend([f"-o{rsc}", f"-s{rpp}"])
    run(cmd, env=rcomp_env)
    return rsc


def link_elf(
    app_name: str,
    spec: AppSpec,
    target: str,
    profile: TargetProfile,
    sdk: Path,
    out_dir: Path,
    luajit_lib: Path,
    luajit_inc_dir: Path,
) -> Path:
    cc = "arm-none-eabi-gcc"
    cxx = "arm-none-eabi-g++"
    ld = "arm-none-eabi-ld"

    libgcc = subprocess.check_output(
        [cc, *profile.arch, *profile.fpu, "-print-libgcc-file-name"], text=True
    ).strip()
    gcc_include = subprocess.check_output([cc, "-print-file-name=include"], text=True).strip()

    common_flags = [
        *profile.arch, *profile.fpu, "-O2", "-fno-math-errno", "-g",
        "-ffunction-sections", "-fdata-sections", "-fshort-enums",
        *SYM_DEFS, profile.marm_def,
        f"-I{out_dir}",
        f"-I{spec.dir}",
        f"-I{COMMON_DIR}",
        f"-I{luajit_inc_dir}",
        f"-I{luajit_inc_dir / 'compat'}",
        *sdk_inc_flags(sdk),
    ]

    prefix_h = COMMON_DIR / "sym_prefix.h"
    c_flags = [
        *common_flags,
        "-std=gnu99", "-fshort-wchar", "-nostdinc", "-Wno-builtin-declaration-mismatch",
        "-isystem", gcc_include,
        "-include", str(prefix_h),
    ]
    cxx_flags = [
        *common_flags,
        "-fshort-wchar", "-fno-exceptions", "-funwind-tables", "-fno-rtti", "-fno-threadsafe-statics",
        "-nostdinc", "-isystem", gcc_include,
        "-std=gnu++98", "-fpermissive", "-D_UNICODE",
        "-include", str(prefix_h),
    ]

    objs: list[str] = []
    elf_path = out_dir / f"{spec.base}.elf"
    lib_dir = sdk / "release" / "armv5" / "lib"

    print(f"[build_example] App: {app_name} | Target: {target} (fpu={profile.elf2e32_fpu})")
    if spec.has_tests:
        suite_obj = out_dir / "test_suite.o"
        print("[build_example] Compiling test_suite.c...")
        run([cc, *c_flags, "-c", str(spec.dir / "test_suite.c"), "-o", str(suite_obj)])
        objs.append(str(suite_obj))

    entry_obj = out_dir / "symbian_entry.o"
    print("[build_example] Compiling common/symbian_entry.cpp...")
    run([cxx, *cxx_flags, "-c", str(COMMON_DIR / "symbian_entry.cpp"), "-o", str(entry_obj)])
    objs.append(str(entry_obj))

    app_obj = out_dir / "main.o"
    print(f"[build_example] Compiling {app_name}/main.cpp...")
    run([cxx, *cxx_flags, "-c", str(spec.dir / "main.cpp"), "-o", str(app_obj)])
    objs.insert(0, str(app_obj))

    print(f"[build_example] Linking {spec.base}.elf (--no-undefined)...")
    run([
        ld, "-shared", "-Bsymbolic", "--gc-sections", "--target1-abs", "--no-undefined",
        "-z", "max-page-size=0x80",
        "-u", "_E32Startup", "-e", "_E32Startup",
        "-T", str(COMMON_DIR / "symbian.ld"),
        *objs,
        str(luajit_lib),
        str(sdk / "release" / "armv5" / "urel" / "usrt2_2.lib"),
        *[str(lib_dir / dso) for dso in LINK_DSOS],
        libgcc,
        "-o", str(elf_path),
    ])
    print(f"[build_example] Built: {elf_path} ({elf_path.stat().st_size} bytes)")
    return elf_path


def package_app(
    spec: AppSpec,
    target: str,
    profile: TargetProfile,
    sdk: Path,
    out_dir: Path,
    elf_path: Path,
    uid: str,
    bc_probe: Path | None,
    no_sign: bool,
    auto_yes: bool,
) -> None:
    tools_dir = LUAJIT_ROOT / "build" / "tools"
    tools = ensure_tools(tools_dir, need_sign=not no_sign, auto_yes=auto_yes)
    elf2e32 = tools["elf2e32"]
    rcomp = tools["rcomp"]
    makesis = tools["makesis"]
    signsis = tools["signsis"]
    lib_dir = sdk / "release" / "armv5" / "lib"

    exe_path = out_dir / f"{spec.base}.exe"
    print("[build_example] Converting ELF -> E32 EXE via elf2e32...")
    run([
        elf2e32,
        f"--elfinput={elf_path}",
        f"--output={exe_path}",
        "--targettype=EXE",
        "--uid1=0x1000007a", "--uid2=0x100039ce", f"--uid3={uid}",
        f"--sid={uid}", "--vid=0x0",
        f"--fpu={profile.elf2e32_fpu}",
        "--heap=0x00080000,0x04000000",
        "--stack=0x00014000",
        f"--libpath={lib_dir}",
    ])
    fix_e32_exe_header(exe_path)
    print(f"[build_example] Built: {exe_path} ({exe_path.stat().st_size} bytes)")

    uidcrc = ensure_uidcrc(tools_dir)
    rcomp_env = os.environ.copy()
    rcomp_env["PATH"] = os.pathsep.join([str(uidcrc.parent), str(Path(rcomp).parent), rcomp_env.get("PATH", "")])

    rsc = compile_rss(rcomp, rcomp_env, spec.dir / f"{spec.base}.rss", out_dir, sdk, spec.base, emit_header=True)
    reg_rsc = compile_rss(rcomp, rcomp_env, spec.dir / f"{spec.base}_reg.rss", out_dir, sdk, f"{spec.base}_reg")

    pkg_lines = [
        "&EN",
        f'#{{ "{spec.title}" }},({uid}),1,0,0',
        f'%{{"{spec.title}"}}',
        f':"{spec.title}"',
        '[0x101F7961], 0, 0, 0, {"Series60ProductID"}',
        "",
        f'"{exe_path}"-"!:\\sys\\bin\\{spec.base}.exe"',
        f'"{reg_rsc}"-"!:\\private\\10003a3f\\import\\apps\\{spec.base}_reg.rsc"',
        f'"{rsc}"-"!:\\resource\\apps\\{spec.base}.rsc"',
        *(f'"{spec.dir / name}"-"!:\\data\\{spec.base}\\{name}"' for name in spec.data_files),
    ]
    if bc_probe is not None:
        pkg_lines.append(f'"{bc_probe}"-"!:\\data\\{spec.base}\\bc_probe.ljbc"')
    pkg_path = out_dir / f"{spec.base}.pkg"
    pkg_path.write_text("\n".join(pkg_lines) + "\n", encoding="utf-8")

    sis_tmp = out_dir / f"{spec.base}.sis"
    sis_out = out_dir / f"{spec.base}_{target}.sisx"
    run([makesis, "-c", pkg_path.name, sis_tmp.name], cwd=out_dir)
    sis_tmp.replace(sis_out)
    print(f"[build_example] Built: {sis_out} ({sis_out.stat().st_size} bytes)")

    if not no_sign and signsis:
        cert, key = ensure_dev_cert(tools_dir)
        signed_out = out_dir / f"{spec.base}_{target}_signed.sisx"
        run([signsis, str(sis_out), str(signed_out), str(cert), str(key), ""])
        sis_out.unlink(missing_ok=True)
        print(f"[build_example] Signed: {signed_out} ({signed_out.stat().st_size} bytes)")


def build_app(app_name: str, target: str, sdk: Path, args: argparse.Namespace) -> int:
    profile = TARGETS[target]
    spec = APP_SPECS[app_name]
    out_dir = LUAJIT_ROOT / "build" / f"{app_name}_{target}"
    uid = getattr(args, spec.uid_arg)

    luajit_lib_dir = LUAJIT_ROOT / "build" / target / "lib"
    luajit_inc_dir = LUAJIT_ROOT / "build" / target / "include"
    luajit_lib = luajit_lib_dir / "libluajit.a"
    if not luajit_lib.is_file() or not (luajit_inc_dir / "lua.h").is_file():
        print(f"[build_example] Building libluajit.a for {target}...")
        lj_cmd = [sys.executable, str(LUAJIT_ROOT / "build.py"), "--target", target, "--sdk", str(sdk)]
        if args.yes:
            lj_cmd.append("--yes")
        run(lj_cmd)

    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "app_config.h").write_text(
        f"#ifndef {spec.macro}_APP_CONFIG_H\n"
        f"#define {spec.macro}_APP_CONFIG_H\n"
        f"#define {spec.macro}_APP_UID {uid}\n"
        f'#define {spec.macro}_TARGET_NAME "{target}"\n'
        "#endif\n",
        encoding="utf-8",
    )
    bc_probe = generate_bc_probe(out_dir) if spec.has_tests else None
    elf_path = link_elf(app_name, spec, target, profile, sdk, out_dir, luajit_lib, luajit_inc_dir)

    if args.elf_only or not spec.package:
        return 0

    package_app(spec, target, profile, sdk, out_dir, elf_path, uid, bc_probe, args.no_sign, args.yes)
    return 0


def parse_uid(val: str) -> str:
    if not re.fullmatch(r"0x[0-9a-fA-F]{8}", val):
        raise argparse.ArgumentTypeError(f"invalid UID (expected 0xXXXXXXXX): {val}")
    return val


def main() -> int:
    ap = argparse.ArgumentParser(description="Build standalone LuaJIT S60v3 example apps (test & REPL).")
    ap.add_argument(
        "--target",
        choices=[*TARGETS, "all"],
        required=True,
        help="S60v3 CPU/FPU profile or 'all'",
    )
    ap.add_argument(
        "--app",
        choices=["minimal", "test", "repl", "all"],
        default="all",
        help="Which example app to build (default: all = test + repl)",
    )
    ap.add_argument(
        "--sdk",
        default=os.environ.get("SYMBIAN_SDK"),
        help="Path to S60v3 SDK Epoc32 directory (auto-downloads into build/s60_sdk/ if omitted)",
    )
    ap.add_argument("--uid", type=parse_uid, default="0xE57A95F1", help="Symbian UID3 for test (default: 0xE57A95F1)")
    ap.add_argument("--repl-uid", type=parse_uid, default="0xE57A95F2", help="Symbian UID3 for repl (default: 0xE57A95F2)")
    ap.add_argument("--elf-only", action="store_true", help="Stop after linking .elf")
    ap.add_argument("--no-sign", action="store_true", help="Do not sign the generated .sisx")
    ap.add_argument("-y", "--yes", action="store_true", help="Auto-confirm local downloads into build/")
    args = ap.parse_args()

    deps.ensure_system_tools(["arm-none-eabi-gcc"], "compiling the Symbian example apps")
    sdk = deps.ensure_sdk(args.sdk, require_libs=True, auto_yes=args.yes)

    targets = list(TARGETS) if args.target == "all" else [args.target]
    apps = ["test", "repl"] if args.app == "all" else [args.app]
    for target in targets:
        for app_name in apps:
            rc = build_app(app_name, target, sdk, args)
            if rc != 0:
                return rc
    return 0


if __name__ == "__main__":
    sys.exit(main())
