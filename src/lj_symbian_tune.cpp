/*
** Optional Symbian S60v3 runtime tuning & VFP mode helpers for LuaJIT.
*/

#include <e32std.h>
#include <hal.h>

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
#include "luajit_symbian.h"

extern "C" int lj_symbian_set_vfp_runfast(int enable) {
  TInt rc = User::SetFloatingPointMode(enable ? EFpModeRunFast : EFpModeIEEENoExceptions);
  return (int)rc;
}

extern "C" int lj_symbian_autotune(struct lua_State *L, int *out_free_ram_kb) {
  TInt free_ram = -1;
  if (HAL::Get(HALData::EMemoryRAMFree, free_ram) != KErrNone || free_ram < 0) {
    free_ram = -1;
  }
  int free_kb = (free_ram >= 0) ? (int)(free_ram / 1024) : -1;
  if (out_free_ram_kb) {
    *out_free_ram_kb = free_kb;
  }

  struct TuneTier {
    int min_free_kb;
    int tier;
    const char *opt_cmd;
    int pause;
    int stepmul;
  };
  static const TuneTier kTiers[] = {
    { 65536, 2,
      "if jit and jit.opt then jit.opt.start('maxtrace=1000','maxrecord=4000','maxmcode=1024','sizemcode=32') end",
      150, 250 },
    { 32768, 1,
      "if jit and jit.opt then jit.opt.start('maxtrace=500','maxrecord=2000','maxmcode=512','sizemcode=32') end",
      120, 300 },
    { -1, 0,
      "if jit and jit.opt then jit.opt.start('maxtrace=300','maxrecord=1500','maxmcode=256','sizemcode=16') end",
      110, 350 },
  };
  const TuneTier *cfg = &kTiers[2];
  for (size_t i = 0; i < sizeof(kTiers) / sizeof(kTiers[0]); ++i) {
    if (free_kb >= kTiers[i].min_free_kb) {
      cfg = &kTiers[i];
      break;
    }
  }

  if (L) {
    if (cfg->opt_cmd && luaL_dostring(L, cfg->opt_cmd) != 0) {
      lua_pop(L, 1);
    }
    lua_gc(L, LUA_GCSETPAUSE, cfg->pause);
    lua_gc(L, LUA_GCSETSTEPMUL, cfg->stepmul);
  }
  return cfg->tier;
}
