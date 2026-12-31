/*
 * Minimal headless example showing how to embed libluajit.a in a
 * Symbian S60v3 C/C++ app (no Avkon UI, CAPABILITY NONE).
 *
 * Build & link check:
 *   python3 examples/build.py --target armv6-vfp --app minimal --elf-only
 */
#include <e32base.h>
#include <e32std.h>
#include <e32debug.h>
#include <stdio.h>

extern "C" {
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
#include "luajit_symbian.h"
}

/* ESTLIB's C runtime init has C++ linkage (_Z6__crt0RiRPPcS2_). */
int __crt0(int &argc, char **&argv, char **&envp);

/* Example C function exposed to Lua. */
static int l_host_add(lua_State *L) {
    lua_Number a = luaL_checknumber(L, 1);
    lua_Number b = luaL_checknumber(L, 2);
    lua_pushnumber(L, a + b);
    return 1;
}

static const luaL_Reg host_lib[] = {
    { "add", l_host_add },
    { NULL, NULL }
};

TInt E32Main() {
    int argc = 0;
    char **argv = NULL;
    char **envp = NULL;
    __crt0(argc, argv, envp);

    lua_State *L = luaL_newstate();
    if (!L) {
        return KErrNoMemory;
    }

    luaL_openlibs(L);

    /* Optional: tune GC and JIT limits based on free RAM. */
    int free_ram_kb = -1;
    lj_symbian_autotune(L, &free_ram_kb);

    /* Optional: expose host C/C++ functions as a Lua module ("host"). */
    luaL_register(L, "host", host_lib);

    /* Locate main.lua on the drive where this EXE is installed (precompiled
     * bytecode from precompile_lua.py works as a drop-in replacement). */
    TFileName fn = RProcess().FileName();
    char drv = (fn.Length() >= 2 && fn[1] == ':') ? (char)fn[0] : 'C';
    if (drv >= 'a' && drv <= 'z') drv = (char)(drv - ('a' - 'A'));
    char path[64];
    snprintf(path, sizeof(path), "%c:\\data\\luajit_minimal\\main.lua", drv);

    if (luaL_dofile(L, path) != 0) {
        const char *err = lua_tostring(L, -1);
        RDebug::Printf("Lua error: %s", err ? err : "(unknown)");
        lua_close(L);
        return KErrGeneral;
    }

    int result = (int)lua_tointeger(L, -1);
    RDebug::Printf("Lua result: %d (free RAM: %d KB)", result, free_ram_kb);

    lua_close(L);
    return (result == 42) ? KErrNone : KErrGeneral;
}
