-- Sample script for LuaJIT REPL on Symbian S60v3
print("Hello from LuaJIT on Symbian!")
local sum = 0
for i = 1, 100 do sum = sum + i end
print("sum(1..100) =", sum)
return jit and jit.version or _VERSION
