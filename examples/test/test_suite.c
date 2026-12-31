#include "test_suite.h"
#include "app_config.h"

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <luajit.h>
#include <luajit_symbian.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Internal port test hooks (not part of the public luajit_symbian.h API). */
extern int lj_symbian_mcode_selftest(void);
extern void *lj_symbian_mcode_alloc(size_t sz, int prot);
extern void lj_symbian_mcode_sync(void *start, void *end);
extern void lj_symbian_mcode_free(void *p, size_t sz);
/* Weak C99 compat shim provided by libluajit.a. */
extern unsigned long long strtoull(const char *nptr, char **endptr, int base);

/* Small-stack static scratch buffers. */
static char g_tmp_buf[256];
static char g_tmp_buf2[128];

typedef int (*TestFn)(char *detail, size_t detail_sz);

struct TestEntry {
    const char *name;
    TestFn fn;
};

static void set_detail(char *detail, size_t sz, const char *fmt, ...) {
    if (!detail || sz == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sz, fmt, ap);
    va_end(ap);
    detail[sz - 1] = '\0';
}

static int helper_vsnprintf(char *buf, size_t sz, const char *fmt, ...) {
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(buf, sz, fmt, ap);
    va_end(ap);
    return n;
}

static int l_now_ms(lua_State *L) {
    lua_pushnumber(L, (lua_Number)ljtest_now_ms());
    return 1;
}

static int l_now_us(lua_State *L) {
    lua_pushnumber(L, (lua_Number)ljtest_now_us());
    return 1;
}

static int l_c_throw_error(lua_State *L) {
    return luaL_error(L, "c_boom");
}

static int l_symbian_err(lua_State *L) {
    int err = ljtest_symbian_err();
    if (err != 0) {
        return luaL_error(L, "symbian_err:%d", err);
    }
    return 0;
}

static int l_log_dir(lua_State *L) {
    lua_pushstring(L, ljtest_log_dir());
    return 1;
}

static int l_data_dir(lua_State *L) {
    lua_pushstring(L, ljtest_data_dir());
    return 1;
}

static int l_free_ram_kb(lua_State *L) {
    lua_pushinteger(L, ljtest_free_ram_kb());
    return 1;
}

static int l_set_vfp_runfast(lua_State *L) {
    int enable = lua_toboolean(L, 1);
    lua_pushinteger(L, lj_symbian_set_vfp_runfast(enable));
    return 1;
}

static int l_alloc_stats(lua_State *L) {
    int active = 0, peak = 0, failed = 0;
    size_t bytes = 0;
    lj_symbian_alloc_stats(&active, &peak, &failed, &bytes);
    lua_pushinteger(L, active);
    lua_pushinteger(L, peak);
    lua_pushinteger(L, failed);
    lua_pushnumber(L, (lua_Number)bytes);
    return 4;
}

static int l_mcode_stats(lua_State *L) {
    size_t committed = 0;
    int used_pages = 0, max_pages = 0;
    lj_symbian_mcode_stats(&committed, &used_pages, &max_pages);
    lua_pushnumber(L, (lua_Number)committed);
    lua_pushinteger(L, used_pages);
    lua_pushinteger(L, max_pages);
    return 3;
}

static int l_autotune(lua_State *L) {
    int free_kb = -1;
    int tier = lj_symbian_autotune(L, &free_kb);
    lua_pushinteger(L, tier);
    lua_pushinteger(L, free_kb);
    return 2;
}

static const char *find_suite_path(void) {
    const char *dir = ljtest_data_dir();
    if (dir && dir[0]) {
        snprintf(g_tmp_buf, sizeof(g_tmp_buf), "%smain.lua", dir);
        FILE *fp = fopen(g_tmp_buf, "rb");
        if (fp) { fclose(fp); return g_tmp_buf; }
    }
    const char *p = "E:\\data\\luajit_test\\main.lua";
    FILE *fp = fopen(p, "rb");
    if (fp) { fclose(fp); return p; }
    return "C:\\data\\luajit_test\\main.lua";
}

static int run_suite_lua_test(const char *test_name, int is_bench,
                              char *detail, size_t detail_sz) {
    lua_State *L = luaL_newstate();
    if (!L) {
        set_detail(detail, detail_sz, "newstate failed");
        return LJTEST_FAIL;
    }
    luaL_openlibs(L);
    const char *data_dir = ljtest_data_dir();
    lua_getglobal(L, "package");
    lua_getfield(L, -1, "path");
    const char *orig_path = lua_tostring(L, -1);
    luaL_Buffer pb;
    luaL_buffinit(L, &pb);
    if (data_dir && data_dir[0]) {
        luaL_addstring(&pb, data_dir);
        luaL_addstring(&pb, "?.lua;");
    }
    luaL_addstring(&pb, "E:\\data\\luajit_test\\?.lua;C:\\data\\luajit_test\\?.lua;");
    if (orig_path) luaL_addstring(&pb, orig_path);
    luaL_pushresult(&pb);
    lua_setfield(L, -3, "path");
    lua_pop(L, 2);

    static const struct {
        const char *name;
        lua_CFunction fn;
    } kCallbacks[] = {
        { "_ljtest_now_ms",          l_now_ms          },
        { "_ljtest_now_us",          l_now_us          },
        { "_c_throw_error",          l_c_throw_error   },
        { "_symbian_err",            l_symbian_err     },
        { "_ljtest_log_dir",         l_log_dir         },
        { "_ljtest_data_dir",        l_data_dir        },
        { "_ljtest_free_ram_kb",     l_free_ram_kb     },
        { "_ljtest_set_vfp_runfast", l_set_vfp_runfast },
        { "_ljtest_alloc_stats",     l_alloc_stats     },
        { "_ljtest_mcode_stats",     l_mcode_stats     },
        { "_ljtest_autotune",        l_autotune        },
    };
    for (size_t i = 0; i < sizeof(kCallbacks) / sizeof(kCallbacks[0]); ++i) {
        lua_pushcfunction(L, kCallbacks[i].fn);
        lua_setglobal(L, kCallbacks[i].name);
    }

    const char *suite_path = find_suite_path();
    if (luaL_dofile(L, suite_path) != 0) {
        set_detail(detail, detail_sz, "suite load: %s", lua_tostring(L, -1));
        lua_close(L);
        return LJTEST_FAIL;
    }
    if (!lua_istable(L, -1)) {
        set_detail(detail, detail_sz, "main.lua did not return a table");
        lua_close(L);
        return LJTEST_FAIL;
    }

    lua_getfield(L, -1, test_name);
    if (!lua_isfunction(L, -1)) {
        set_detail(detail, detail_sz, "missing suite.%s", test_name);
        lua_close(L);
        return LJTEST_FAIL;
    }

    if (lua_pcall(L, 0, 2, 0) != 0) {
        set_detail(detail, detail_sz, "error: %s", lua_tostring(L, -1));
        lua_close(L);
        return LJTEST_FAIL;
    }

    int ok = lua_toboolean(L, -2);
    const char *msg = lua_isstring(L, -1) ? lua_tostring(L, -1) : (ok ? "OK" : "FAIL");
    set_detail(detail, detail_sz, "%s", msg);
    lua_close(L);
    if (!ok) return LJTEST_FAIL;
    return is_bench ? LJTEST_BENCH : LJTEST_PASS;
}

/* 1. sys_info */
static int test_sys_info(char *detail, size_t detail_sz) {
    lua_State *L = luaL_newstate();
    const char *arch = "?";
    const char *os = "?";
    if (L) {
        luaL_openlibs(L);
        lua_getglobal(L, "jit");
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "arch");
            if (lua_isstring(L, -1)) arch = lua_tostring(L, -1);
            lua_getfield(L, -2, "os");
            if (lua_isstring(L, -1)) os = lua_tostring(L, -1);
            snprintf(g_tmp_buf2, sizeof(g_tmp_buf2), "%s/%s", arch, os);
        } else {
            snprintf(g_tmp_buf2, sizeof(g_tmp_buf2), "no-jit-table");
        }
        lua_close(L);
    } else {
        snprintf(g_tmp_buf2, sizeof(g_tmp_buf2), "no-state");
    }
    ljtest_sys_info(g_tmp_buf, sizeof(g_tmp_buf));
    set_detail(detail, detail_sz, "%s %s %s %s",
               LJTEST_TARGET_NAME, LUAJIT_VERSION, g_tmp_buf2, g_tmp_buf);
    return LJTEST_INFO;
}

/* 2. c99_compat */
static int test_c99_compat(char *detail, size_t detail_sz) {
    int n = snprintf(g_tmp_buf, 8, "0123456789ABCDEF");
    if (n != 16 || g_tmp_buf[7] != '\0' || strcmp(g_tmp_buf, "0123456") != 0) {
        set_detail(detail, detail_sz, "snprintf trunc n=%d '%s'", n, g_tmp_buf);
        return LJTEST_FAIL;
    }
    n = helper_vsnprintf(g_tmp_buf, sizeof(g_tmp_buf), "%s=%d:%x", "v", 42, 0xCAFE);
    if (n != 9 || strcmp(g_tmp_buf, "v=42:cafe") != 0) {
        set_detail(detail, detail_sz, "vsnprintf n=%d '%s'", n, g_tmp_buf);
        return LJTEST_FAIL;
    }
    volatile double huge_val = 1e308;
    n = snprintf(g_tmp_buf, sizeof(g_tmp_buf), "%.6f", (double)huge_val);
    if (n <= 0 || n >= 64 || g_tmp_buf[0] == '\0') {
        set_detail(detail, detail_sz, "huge float n=%d '%s'", n, g_tmp_buf);
        return LJTEST_FAIL;
    }
    n = snprintf(g_tmp_buf, sizeof(g_tmp_buf), "%08.2f", -3.5);
    if (n != 8 || strcmp(g_tmp_buf, "-0003.50") != 0) {
        set_detail(detail, detail_sz, "%%08.2f got '%s'", g_tmp_buf);
        return LJTEST_FAIL;
    }
    volatile double inf_val = 1.0 / 0.0;
    n = snprintf(g_tmp_buf, sizeof(g_tmp_buf), "%F", (double)inf_val);
    if (n != 3 || strcmp(g_tmp_buf, "INF") != 0) {
        set_detail(detail, detail_sz, "%%F got '%s'", g_tmp_buf);
        return LJTEST_FAIL;
    }
    n = snprintf(g_tmp_buf, sizeof(g_tmp_buf), "%.2Lf", (long double)12.25);
    if (n != 5 || strcmp(g_tmp_buf, "12.25") != 0) {
        set_detail(detail, detail_sz, "%%Lf got '%s'", g_tmp_buf);
        return LJTEST_FAIL;
    }
    char *dup = strdup("symbian-luajit");
    if (!dup || strcmp(dup, "symbian-luajit") != 0) {
        free(dup);
        set_detail(detail, detail_sz, "strdup failed");
        return LJTEST_FAIL;
    }
    free(dup);

    char *end = NULL;
    unsigned long long v10 = strtoull("18446744073709551615", &end, 10);
    if (v10 != 0xFFFFFFFFFFFFFFFFULL || !end || *end != '\0') {
        set_detail(detail, detail_sz, "strtoull base10 failed");
        return LJTEST_FAIL;
    }
    end = NULL;
    unsigned long long v16 = strtoull("0xFFFFFFFFFFFFFFFF", &end, 16);
    if (v16 != 0xFFFFFFFFFFFFFFFFULL || !end || *end != '\0') {
        set_detail(detail, detail_sz, "strtoull base16 failed");
        return LJTEST_FAIL;
    }

    const char *dir = ljtest_log_dir();
    snprintf(g_tmp_buf, sizeof(g_tmp_buf), "%sljtest_rm.tmp", dir ? dir : "C:\\");
    FILE *fp = fopen(g_tmp_buf, "wb");
    if (fp) {
        fputc('x', fp);
        fclose(fp);
        if (remove(g_tmp_buf) != 0) {
            set_detail(detail, detail_sz, "remove failed on %s", g_tmp_buf);
            return LJTEST_FAIL;
        }
    }
    set_detail(detail, detail_sz, "snprintf/vsnprintf/strdup/strtoull/remove OK");
    return LJTEST_PASS;
}

/* 3. mcode_selftest */
static int test_mcode_selftest(char *detail, size_t detail_sz) {
    int rc = lj_symbian_mcode_selftest();
    if (rc != 42) {
        set_detail(detail, detail_sz, "selftest rc=%d (expected 42)", rc);
        return LJTEST_FAIL;
    }
    set_detail(detail, detail_sz, "CreateLocalCode + IMB_Range rc=42");
    return LJTEST_PASS;
}

/* 4. mcode_icache_reuse */
static int test_mcode_icache_reuse(char *detail, size_t detail_sz) {
    typedef int (*Fn)(void);
    void *p1 = lj_symbian_mcode_alloc(4096, 2);
    if (!p1) {
        set_detail(detail, detail_sz, "alloc1 failed");
        return LJTEST_FAIL;
    }
    volatile unsigned int *c1 = (volatile unsigned int *)p1;
    c1[0] = 0xE3A0000Bu; /* mov r0, #11 */
    c1[1] = 0xE12FFF1Eu; /* bx lr */
    lj_symbian_mcode_sync(p1, (void *)((char *)p1 + 8));
    int r1 = ((Fn)p1)();
    lj_symbian_mcode_free(p1, 4096);
    if (r1 != 11) {
        set_detail(detail, detail_sz, "call1=%d (expected 11)", r1);
        return LJTEST_FAIL;
    }

    void *p2 = lj_symbian_mcode_alloc(4096, 2);
    if (!p2) {
        set_detail(detail, detail_sz, "alloc2 failed");
        return LJTEST_FAIL;
    }
    volatile unsigned int *c2 = (volatile unsigned int *)p2;
    c2[0] = 0xE3A0004Du; /* mov r0, #77 */
    c2[1] = 0xE12FFF1Eu; /* bx lr */
    lj_symbian_mcode_sync(p2, (void *)((char *)p2 + 8));
    int r2 = ((Fn)p2)();
    lj_symbian_mcode_free(p2, 4096);
    if (r2 != 77) {
        set_detail(detail, detail_sz, "call2=%d (expected 77)", r2);
        return LJTEST_FAIL;
    }
    set_detail(detail, detail_sz, "p1=%p(11) p2=%p(77)", p1, p2);
    return LJTEST_PASS;
}

/* Lua tests & benchmarks loaded from !:\data\luajit_test\main.lua */
#define LUA_TEST_LIST(X) \
    X(lua_arith_fp,       0) \
    X(lua_strings_tables, 0) \
    X(lua_coro_pcall,     0) \
    X(symbian_err_bridge, 0) \
    X(disabled_apis,      0) \
    X(file_io_require,    0) \
    X(lua_bytecode_ljbc,  0) \
    X(jit_attach_compile, 0) \
    X(jit_side_traces,    0) \
    X(jit_flush_reuse,    0) \
    X(jit_arena_pressure, 0) \
    X(jit_high_mcode,     0) \
    X(gc_alloc_stress,    0) \
    X(oom_recovery,       0) \
    X(symbian_autotune,   0) \
    X(bench_int_loop,     1) \
    X(bench_fp_loop,      1) \
    X(bench_fp_runfast,   1) \
    X(bench_table_loop,   1) \
    X(bench_gc_frame,     1)

#define DEFINE_LUA_TEST(name, is_bench) \
    static int test_##name(char *d, size_t s) { return run_suite_lua_test(#name, is_bench, d, s); }
LUA_TEST_LIST(DEFINE_LUA_TEST)
#undef DEFINE_LUA_TEST

#define LUA_TEST_ENTRY(name, is_bench) { #name, test_##name },
static const struct TestEntry g_tests[] = {
    { "sys_info",           test_sys_info           },
    { "c99_compat",         test_c99_compat         },
    { "mcode_selftest",     test_mcode_selftest     },
    { "mcode_icache_reuse", test_mcode_icache_reuse },
    LUA_TEST_LIST(LUA_TEST_ENTRY)
};
#undef LUA_TEST_ENTRY

int ljtest_count(void) {
    return (int)(sizeof(g_tests) / sizeof(g_tests[0]));
}

const char *ljtest_name(int idx) {
    if (idx < 0 || idx >= ljtest_count()) return "";
    return g_tests[idx].name;
}

int ljtest_run_one(int idx, char *detail, size_t detail_sz, int *elapsed_ms) {
    if (idx < 0 || idx >= ljtest_count()) {
        set_detail(detail, detail_sz, "bad index");
        if (elapsed_ms) *elapsed_ms = 0;
        return LJTEST_FAIL;
    }
    if (detail && detail_sz > 0) detail[0] = '\0';
    unsigned int t0 = ljtest_now_ms();
    int rc = g_tests[idx].fn(detail, detail_sz);
    unsigned int dt = ljtest_now_ms() - t0;
    if (elapsed_ms) *elapsed_ms = (int)dt;
    return rc;
}
