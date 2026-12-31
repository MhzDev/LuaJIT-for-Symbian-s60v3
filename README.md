## LuaJIT for Symbian S60v3 (+ Lua REPL App)

LuaJIT 2.1 for Symbian S60v3 phones.
Embed Lua 5.1 (hand-written ARM assembly interpreter + optional ARM JIT) in any Symbian C/C++ app.

> **JIT on or off?** Even with `jit.off()`, LuaJIT's ARM interpreter is very fast. On complex real-world apps (heavy branching, lots of Lua code, low RAM), `jit.on()` can actually hurt performance and memory usage due to trace compilation overhead and cache pressure.
> So test both to see what makes sense for your app.

(Tested on **Nokia N95 8GB**)

Building from source requires **macOS, Linux, or Windows WSL2** (prebuilt releases work anywhere).

<!-- DOWNLOAD_START -->

## What to download

### 1. Developing a Symbian app with Lua?

Grab `libluajit-s60v3-<target>.tar.gz`: contains `lib/libluajit.a` and `include/` headers ready to link:

- [libluajit-s60v3-armv6-vfp.tar.gz](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/libluajit-s60v3-armv6-vfp.tar.gz)
- [libluajit-s60v3-armv6.tar.gz](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/libluajit-s60v3-armv6.tar.gz)
- [libluajit-s60v3-armv5.tar.gz](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/libluajit-s60v3-armv5.tar.gz)

> **Note:** You can also run `precompile_lua.py` from the repo to precompile `.lua` files to stripped ARM32 bytecode matching Symbian's flags (`FR2=0`, `FFI=0`, little-endian), which can improve performance. It builds a cached native host LuaJIT with your C compiler + `make`.

### 2. Want an interactive Lua console (REPL)?

Install `luajit-repl-s60v3-<target>.sisx` on your phone or EKA2L1. Drop custom `.lua` scripts into `E:\data\luajit_repl\` (or `C:\data\luajit_repl\`) and run them with `run("file.lua")`:

- [luajit-repl-s60v3-armv6-vfp.sisx](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/luajit-repl-s60v3-armv6-vfp.sisx)
- [luajit-repl-s60v3-armv6.sisx](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/luajit-repl-s60v3-armv6.sisx)
- [luajit-repl-s60v3-armv5.sisx](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/luajit-repl-s60v3-armv5.sisx)

<img src="docs/screenshot_repl.png" alt="LuaJIT REPL running in EKA2L1" width="360">

### 3. Want to test and benchmark LuaJIT?

Install `luajit-test-s60v3-<target>.sisx`. It runs `main.lua` from `!:\data\luajit_test\` and writes logs to `E:\luajit_test.log` (or `C:\luajit_test.log`):

- [luajit-test-s60v3-armv6-vfp.sisx](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/luajit-test-s60v3-armv6-vfp.sisx)
- [luajit-test-s60v3-armv6.sisx](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/luajit-test-s60v3-armv6.sisx)
- [luajit-test-s60v3-armv5.sisx](https://github.com/MhzDev/LuaJIT-for-Symbian-s60v3/releases/latest/download/luajit-test-s60v3-armv5.sisx)

<img src="docs/screenshot_test.png" alt="LuaJIT Test running in EKA2L1" width="360">

## Which target?


| Target      | Nokia Phones                                                         |
| ----------- | -------------------------------------------------------------------- |
| `armv6-vfp` | N95, N95 8GB, N82, N93, N93i, E90                                    |
| `armv6`     | N81, N85, N86, N79, N78, E51, E52, E55, E71, E72, 6120c, 6720c, 5320 |
| `armv5`     | N73, N80, N91, N96, E50, E61, E65*(universal fallback)*              |

<!-- DOWNLOAD_END -->

## Embed in Your App

Extract `libluajit-s60v3-<target>.tar.gz`:

- `lib/libluajit.a`: static library (includes weak C99 shims: `snprintf`, `vsnprintf`, `remove`, `strdup`, `strtoull`)
- `include/`
  - `lua.h`, `lualib.h`, `lauxlib.h`, `luaconf.h`, `luajit.h`: standard LuaJIT headers
  - `luajit_symbian.h`: Symbian helpers:
    - `lj_symbian_autotune(L, &free_ram_kb)`: tune GC/JIT limits for available RAM
    - `lj_symbian_set_vfp_runfast(enable)`: toggle VFP RunFast mode
    - `lj_symbian_alloc_stats(...)` / `lj_symbian_mcode_stats(...)`: memory & JIT arena stats
  - `compat/`: minimal C99 headers for GCCE/Symbian builds
  - `jit/vmdef.lua`: LuaJIT VM definitions

### Examples

- **[examples/minimal/main.cpp](examples/minimal/main.cpp)**: smallest headless embedding template. It calls `luaL_newstate`, `luaL_openlibs`, `lj_symbian_autotune`, `luaL_register`, `luaL_dostring`, then `lua_close`.
- **[examples/repl/main.cpp](examples/repl/main.cpp)**: interactive Avkon Lua console app (`CAPABILITY NONE`).
- **[examples/test/test_suite.c](examples/test/test_suite.c)** (+ [main.cpp](examples/test/main.cpp), [main.lua](examples/test/main.lua)): port verification & benchmark suite.

### Minimal link setup (`arm-none-eabi-gcc`)

- **Headers:** `-Iinclude -Iinclude/compat` (plus your S60v3 SDK include dirs)
- **Key flags:** `-marm -fshort-wchar -fshort-enums -fno-math-errno -D__SYMBIAN32__ -D__GCCE__ -D__EPOC32__ -D__MARM__ -D__EABI__` (and `-mfpu=vfpv2 -mfloat-abi=softfp` for `armv6-vfp`, or `-mfloat-abi=soft` for `armv6`/`armv5`)
- **Required libraries for `libluajit.a`:** `libluajit.a`, `usrt2_2.lib`, `euser.dso`, `efsrv.dso`, `hal.dso`, `estlib.dso`, `drtaeabi.dso`, and `libgcc` (Avkon UI apps additionally link `ws32.dso`, `cone.dso`, `eikcore.dso`, `apparc.dso`, `avkon.dso`, `gdi.dso`, `fbscli.dso`).
- **Standalone GCCE entry & linker script:** [examples/common/symbian_entry.cpp](examples/common/symbian_entry.cpp), [examples/common/symbian.ld](examples/common/symbian.ld), and [examples/common/sym_prefix.h](examples/common/sym_prefix.h) are only needed for raw `arm-none-eabi-gcc` + `elf2e32_next` builds (standard SDK/MMP builds supply their own entry point).

See [examples/build.py](examples/build.py) for the full automated build and packaging script (`python3 examples/build.py --target armv6-vfp --app minimal --elf-only`), or build `libluajit.a` from source with `python3 build.py --target armv6-vfp`.

## Regenerating Target Files (maintainers)

The generated target files under `targets/` are committed and used directly by normal builds. To regenerate them on macOS, Linux, or Windows WSL:

```sh
python3 targets/generate.py --target armv6-vfp -y   # or --target all
```

This builds a 32-bit `wasm32-wasi` `buildvm` with Zig (pinned version, downloaded into `build/tools/zig/` if needed), compiles native `minilua` with your C compiler, and runs `buildvm` via Node.js. Only this maintainer tool needs Node.js and Zig.

## Precompile `.lua` Files

Compile `.lua` sources to stripped ARM32 LuaJIT bytecode ahead of time for faster startup and lower RAM usage (uses a cached native host LuaJIT built with your C compiler + `make`):

```sh
python3 precompile_lua.py --assets <lua_dir> --out <out_dir>
```

## Limitations & Good to Know

- **No FFI / subprocesses:** `LUAJIT_DISABLE_FFI` is set; `os.execute` and `io.popen` are unsupported.
- **Threads:** Allocator and JIT mcode slow paths use `RMutex`. Keep each `lua_State` on one thread.
- **JIT memory:** Uses a single `RChunk::CreateLocalCode` arena synced with `User::IMB_Range`. Disable at runtime with `jit.off()`.
- **Low-RAM phones (64-128 MB):** Prefer `collectgarbage("step")` in frame loops and `lj_symbian_autotune()` on startup.
- **Benchmarks:** EKA2L1 timings do not reflect real ARM9/ARM11 hardware. Test on a phone for real numbers.

## License

MIT. See [LICENSE](LICENSE). LuaJIT is Copyright (C) 2005-2026 Mike Pall (MIT). No Symbian SDK or Nokia ROM files are included.
