-- LuaJIT S60v3 hardware test & short-benchmark suite.
-- Installed to !:\data\luajit_test\main.lua and loaded by test_suite.c.
-- Host provides globals: _ljtest_now_ms(), _ljtest_now_us(), _c_throw_error().

local M = {}

local function now_us()
    if _ljtest_now_us then return _ljtest_now_us() end
    return _ljtest_now_ms() * 1000
end

local function elapsed_us(t0, t1)
    local d = t1 - t0
    if d < 0 then d = d + 4294967296 end
    return d
end

local function median(t)
    table.sort(t)
    return t[math.floor((#t + 1) / 2)]
end

local function measure_runs(fn, runs)
    local last
    local samples = {}
    for i = 1, (runs or 5) do
        local t0 = now_us()
        last = fn()
        samples[i] = elapsed_us(t0, now_us())
    end
    return median(samples), last
end

local function make_trace_counter()
    local st = { traces = 0, aborts = 0, mcode_aborts = 0 }
    local cb = function(what, _, _, _, otr)
        if what == "stop" then
            st.traces = st.traces + 1
        elseif what == "abort" then
            st.aborts = st.aborts + 1
            local rs = tostring(otr)
            if string.find(rs, "mcode") or string.find(rs, "MCODE") then
                st.mcode_aborts = st.mcode_aborts + 1
            end
        end
    end
    return cb, st
end

local function bench(fn, check_fp)
    jit.off()
    fn() -- warmup
    local off_us, r_off = measure_runs(fn, 5)

    jit.flush()
    jit.on()
    fn() -- warmup & compile traces
    fn()
    local on_us, r_on = measure_runs(fn, 5)

    local diff = math.abs(r_off - r_on)
    if (check_fp and diff > 1e-6) or (not check_fp and diff ~= 0) then
        return false, string.format("mismatch off=%.6f on=%.6f", r_off, r_on)
    end
    local speedup = (on_us > 0) and (off_us / on_us) or 0.0
    return true, string.format("off=%.1fms on=%.1fms (%.1fx)", off_us / 1000.0, on_us / 1000.0, speedup)
end

function M.lua_arith_fp()
    jit.off()
    local nan = 0 / 0
    assert(nan ~= nan, "nan")
    local inf = 1 / 0
    assert(inf == math.huge and -inf == -math.huge, "inf")
    local nz = -0.0
    assert(1 / nz == -math.huge, "negzero")
    assert(math.abs(math.sin(0)) < 1e-12, "sin0")
    assert(math.abs(math.cos(0) - 1) < 1e-12, "cos0")
    assert(math.abs(math.sqrt(2) - 1.4142135623730951) < 1e-12, "sqrt2")
    assert(math.floor(-2.3) == -3, "floor")
    local b = require("bit")
    assert(b.band(0xFF0F, 0x0FFF) == 0x0F0F, "band")
    assert(b.bor(0x10, 0x01) == 0x11, "bor")
    assert(b.bxor(0xAA, 0x55) == 0xFF, "bxor")
    assert(b.lshift(1, 5) == 32, "lshift")
    assert(b.rshift(32, 3) == 4, "rshift")
    assert(b.arshift(-16, 2) == -4, "arshift")
    assert(b.rol(1, 4) == 16, "rol")
    assert(b.bswap(0x12345678) == 0x78563412, "bswap")
    return true, "NaN/Inf/-0/math/bit OK"
end

function M.lua_strings_tables()
    jit.off()
    local s = string.format("%d %u %x %.4f %q %s", -7, 42, 0xab, 3.14159, "hi", "ok")
    assert(s == '-7 42 ab 3.1416 "hi" ok', s)
    local g = string.gsub("a1b2c3", "%d", "#")
    assert(g == "a#b#c#", g)
    local cnt = 0
    for _ in string.gmatch("one two three", "%a+") do cnt = cnt + 1 end
    assert(cnt == 3, "gmatch")
    local mt = {
        __index = function(_, k) return k == "magic" and 99 or nil end,
        __newindex = function(t, k, v) rawset(t, k, v * 2) end,
        __add = function(a, b) return a.v + b.v end,
    }
    local a = setmetatable({ v = 10 }, mt)
    local b = setmetatable({ v = 32 }, mt)
    assert(a.magic == 99, "__index")
    a.x = 7
    assert(rawget(a, "x") == 14, "__newindex")
    assert(a + b == 42, "__add")
    local function make_acc(n)
        return function(d) n = n + d; return n end
    end
    local acc = make_acc(5)
    assert(acc(3) == 8 and acc(2) == 10, "closure")
    return true, "format/gsub/gmatch/mt/closure OK"
end

function M.lua_coro_pcall()
    jit.off()
    local co = coroutine.create(function(x)
        local y = coroutine.yield(x + 1)
        return y * 2
    end)
    local ok1, v1 = coroutine.resume(co, 10)
    assert(ok1 and v1 == 11, "coro1")
    local ok2, v2 = coroutine.resume(co, 21)
    assert(ok2 and v2 == 42, "coro2")
    local pok = pcall(function() return pcall(_c_throw_error) end)
    assert(pok == true, "outer pcall")
    local xok, xerr = xpcall(_c_throw_error, function(e) return "caught:" .. tostring(e) end)
    assert(not xok and string.find(xerr, "caught:.*c_boom"), tostring(xerr))
    local ok3, err3 = pcall(_c_throw_error)
    assert(not ok3 and string.find(err3, "c_boom"), tostring(err3))
    return true, "coro/pcall/xpcall/C-error OK"
end

function M.symbian_err_bridge()
    local ok, err = pcall(_symbian_err)
    if ok or not string.find(tostring(err), "symbian_err:%-") then
        return false, string.format("ok=%s err=%s", tostring(ok), tostring(err))
    end
    return true, "HAL err -> luaL_error -> pcall OK"
end

function M.disabled_apis()
    local ffi_ok = pcall(require, "ffi")
    if ffi_ok then
        return false, "ffi unexpectedly available"
    end
    local exec_status = "nil"
    if os and os.execute then
        local ok, r = pcall(os.execute, "echo hi")
        exec_status = ok and ("ret=" .. tostring(r)) or "err"
    end
    local popen_status = "nil"
    if io and io.popen then
        local ok, r = pcall(io.popen, "echo hi")
        popen_status = ok and ("ret=" .. tostring(r)) or "err"
    end
    return true, string.format("ffi=off os.execute=%s io.popen=%s", exec_status, popen_status)
end

function M.file_io_require()
    local mod = require("helper_mod")
    if not mod or mod.mul(6, 7) ~= 42 then
        return false, "require('helper_mod') failed"
    end
    local path = _ljtest_log_dir() .. "ljex_io.tmp"
    local f, ferr = io.open(path, "wb")
    if not f then
        return false, "io.open write: " .. tostring(ferr)
    end
    f:write("symbian-io-ok")
    f:close()
    local r, rerr = io.open(path, "rb")
    if not r then
        os.remove(path)
        return false, "io.open read: " .. tostring(rerr)
    end
    local data = r:read("*a")
    r:close()
    os.remove(path)
    if data ~= "symbian-io-ok" then
        return false, "read mismatch: " .. tostring(data)
    end
    return true, "require(helper_mod) + io.open on " .. _ljtest_log_dir() .. " OK"
end

function M.lua_bytecode_ljbc()
    jit.off()
    local fn = function(a, b) return a * 10 + b end
    local dumped = string.dump(fn)
    local fn2 = assert(loadstring(dumped))
    assert(fn2(4, 2) == 42, "dump roundtrip")

    local bc_fn = (_ljtest_data_dir and loadfile(_ljtest_data_dir() .. "bc_probe.ljbc"))
        or loadfile("E:\\data\\luajit_test\\bc_probe.ljbc")
        or loadfile("C:\\data\\luajit_test\\bc_probe.ljbc")
    if bc_fn then
        local res = bc_fn()
        if res ~= 42 then
            return false, string.format("ljbc res=%s (expected 42)", tostring(res))
        end
        return true, "dump roundtrip + precompiled .ljbc OK"
    end
    return true, "dump roundtrip OK (no bc_probe.ljbc)"
end

function M.jit_attach_compile()
    local function work()
        local s = 0
        for i = 1, 5000 do s = s + i end
        local f = 1.0
        for i = 1, 2000 do f = f + 0.5 * i end
        local t = { 1, 2, 3, 4 }
        local ts = 0
        for i = 1, 2000 do
            local k = (i % 4) + 1
            t[k] = t[k] + 1
            ts = ts + t[k]
        end
        return s, f, ts
    end
    jit.off()
    local s0, f0, ts0 = work()
    local cb, st = make_trace_counter()
    jit.attach(cb, "trace")
    jit.on()
    local s1, f1, ts1 = work()
    jit.attach(cb)
    if s0 ~= s1 or f0 ~= f1 or ts0 ~= ts1 then
        return false, "result mismatch off vs on"
    end
    local msg = string.format("traces=%d aborts=%d mcode_ab=%d", st.traces, st.aborts, st.mcode_aborts)
    return (st.traces > 0 and st.mcode_aborts == 0), msg
end

function M.jit_side_traces()
    jit.on()
    local acc = 0
    local t = { a = 1, b = 2, c = 3 }
    for i = 1, 10000 do
        local r = i % 4
        if r == 0 then acc = acc + i
        elseif r == 1 then acc = acc - i
        elseif r == 2 then acc = acc + t.a + t.b
        else acc = acc + t.c end
    end
    if acc ~= 22500 then
        return false, string.format("acc=%d (expected 22500)", acc)
    end
    return true, "branchy side traces acc=22500 OK"
end

function M.jit_flush_reuse()
    jit.on()
    local s = 0
    for _ = 1, 2000 do s = s + 1 end
    assert(s == 2000, "A")
    jit.flush()
    s = 0
    for _ = 1, 2000 do s = s + 2 end
    assert(s == 4000, "B")
    jit.flush()
    s = 0
    for _ = 1, 2000 do s = s + 3 end
    assert(s == 6000, "C")
    return true, "3 compile/flush cycles OK"
end

function M.jit_arena_pressure()
    local cb, st = make_trace_counter()
    jit.attach(cb, "trace")
    jit.on()
    for k = 1, 48 do
        local code = string.format("local s=0; for i=1,500 do s=s+i+%d end; return s", k)
        local fn = assert(loadstring(code))
        local r = fn()
        assert(r == 125250 + 500 * k, "k=" .. k)
    end
    jit.attach(cb)
    local msg = string.format("traces=%d mcode_ab=%d", st.traces, st.mcode_aborts)
    return (st.traces >= 40 and st.mcode_aborts == 0), msg
end

function M.jit_high_mcode()
    jit.opt.start("maxmcode=1024", "sizemcode=32")
    local ram0 = _ljtest_free_ram_kb()
    local cb, st = make_trace_counter()
    jit.attach(cb, "trace")
    jit.on()
    for k = 1, 120 do
        local code = string.format(
            "local s=0; for i=1,300 do local x=i+%d; s=s+(x*3)-(x%%5) end; return s", k)
        local fn = assert(loadstring(code))
        local r = fn()
        if type(r) ~= "number" then return false, "bad result k=" .. k end
    end
    jit.attach(cb)
    local ram1 = _ljtest_free_ram_kb()
    local msg = string.format("traces=%d ab=%d mcode_ab=%d ram=%d->%dKB",
                              st.traces, st.aborts, st.mcode_aborts, ram0, ram1)
    return (st.traces >= 100 and st.mcode_aborts == 0), msg
end

function M.gc_alloc_stress()
    collectgarbage("collect")
    local base = collectgarbage("count")
    for _ = 1, 5 do
        local tmp = {}
        for i = 1, 2000 do
            tmp[i] = { x = i, s = "str_" .. i, f = function() return i end }
        end
        tmp = nil
        collectgarbage("collect")
    end
    local after = collectgarbage("count")
    local msg = string.format("base=%.1fKB after=%.1fKB", base, after)
    return (after <= base + 128.0), msg
end

function M.oom_recovery()
    local chunk = string.rep("A", 262144)
    local n = 0
    local ok, err = pcall(function()
        local t = {}
        for i = 1, 256 do
            t[i] = chunk .. tostring(i)
            n = i
        end
    end)
    collectgarbage("collect")
    local probe = { 1, 2, 3, 4 }
    assert(probe[4] == 4, "post-oom alloc")
    if ok then
        return true, string.format("cap-safe (%d MB)", math.floor(n / 4))
    end
    return true, string.format("caught OOM at %d MB: %s", math.floor(n / 4), tostring(err))
end

function M.symbian_autotune()
    local tier, free_kb = _ljtest_autotune()
    local active, peak, failed, bytes = _ljtest_alloc_stats()
    local mc_comm, mc_used, mc_max = _ljtest_mcode_stats()
    return true, string.format("tier=%d ram=%dKB chunks=%d/%d/f=%d/%dKB mc=%dKB(%d/%d)",
                               tier, free_kb, active, peak, failed, math.floor(bytes / 1024),
                               math.floor(mc_comm / 1024), mc_used, mc_max)
end

function M.bench_int_loop()
    return bench(function()
        local band, bxor, lshift = bit.band, bit.bxor, bit.lshift
        local s = 0
        for i = 1, 1000000 do
            s = band(bxor(s + i, lshift(i, 3)), 0xFFFFFF)
        end
        return s
    end, false)
end

function M.bench_fp_loop()
    return bench(function()
        local sqrt = math.sqrt
        local s = 1.0
        for i = 1, 250000 do
            s = s + sqrt(i * 1.25 + 0.5) * 0.001
        end
        return s
    end, true)
end

function M.bench_fp_runfast()
    local function fp_work()
        local sqrt = math.sqrt
        local s = 1.0
        for i = 1, 250000 do
            s = s + sqrt(i * 1.25 + 0.5) * 0.001
        end
        return s
    end
    jit.on()
    _ljtest_set_vfp_runfast(false)
    fp_work()
    local ieee_us, r0 = measure_runs(fp_work, 5)

    local rc = _ljtest_set_vfp_runfast(true)
    fp_work()
    local rf_us, r1 = measure_runs(fp_work, 5)
    _ljtest_set_vfp_runfast(false)

    if math.abs(r0 - r1) > 1e-6 then
        return false, string.format("mismatch ieee=%.6f rf=%.6f", r0, r1)
    end
    local speedup = (rf_us > 0) and (ieee_us / rf_us) or 0.0
    return true, string.format("rc=%d ieee=%.1fms runfast=%.1fms (%.2fx)",
                               rc, ieee_us / 1000.0, rf_us / 1000.0, speedup)
end

function M.bench_table_loop()
    return bench(function()
        local t = { 1, 2, 3, 4, 5, 6, 7, 8, a = 3, b = 5 }
        local s = 0
        for i = 1, 400000 do
            local k = (i % 8) + 1
            local v = t[k] + t.a - t.b
            t[k] = v
            s = s + v
        end
        return s
    end, false)
end

function M.bench_gc_frame()
    jit.on()
    collectgarbage("collect")
    local total_us, max_us = 0, 0
    for f = 1, 120 do
        local t0 = now_us()
        local frame = {}
        for i = 1, 40 do
            frame[i] = { x = i, y = f, tag = "e" .. i }
        end
        collectgarbage("step", 8)
        local dt = elapsed_us(t0, now_us())
        total_us = total_us + dt
        if dt > max_us then max_us = dt end
    end
    local active, peak, failed = _ljtest_alloc_stats()
    return true, string.format("avg=%.2fms max=%.2fms chunks=%d/%d/f=%d",
                               (total_us / 120.0) / 1000.0, max_us / 1000.0, active, peak, failed)
end

return M
