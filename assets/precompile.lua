local root = arg[1]
assert(root and root ~= "", "missing asset root")
local function shquote(s)
  return "'" .. s:gsub("'", "'\\''") .. "'"
end
local p = assert(io.popen("find " .. shquote(root) .. " -type f -name '*.lua'"))
local n = 0
local band = bit.band
for f in p:lines() do
  -- "W" asks an FR2/GC64 host to emit FR2=0 bytecode (ignored on FR2=0 hosts).
  local fn, err = loadfile(f, "tW")
  if not fn then error(f .. ": " .. tostring(err)) end
  local bc = string.dump(fn, "sd")  -- strip debug info, deterministic table order
  local b1, b2, b3, ver, flags = bc:byte(1, 5)
  assert(b1 == 0x1b and b2 == 0x4c and b3 == 0x4a, f .. ": missing LJ header")
  assert(ver == 2, f .. ": unexpected BCDUMP_VERSION=" .. tostring(ver))
  assert(band(flags, 0x01) == 0, f .. ": unexpected big-endian flag")
  assert(band(flags, 0x04) == 0, f .. ": unexpected FFI flag")
  assert(band(flags, 0x08) == 0, f .. ": unexpected FR2 flag")
  assert(band(flags, 0xffffffe0) == 0, f .. ": unknown flags=" .. tostring(flags))
  local tmp = f .. ".ljtmp"
  local h = assert(io.open(tmp, "wb"))
  h:write(bc)
  h:close()
  assert(os.rename(tmp, f))
  n = n + 1
end
p:close()
assert(n > 0, "no .lua files found under " .. root)
print("[luajit-bc] precompiled & verified " .. n .. " .lua files (FR2=0, FFI=0, LE, stripped)")
