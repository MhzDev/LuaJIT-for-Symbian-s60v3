#ifndef LUAJIT_SYMBIAN_H
#define LUAJIT_SYMBIAN_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct lua_State;

void lj_symbian_alloc_stats(int *active, int *peak, int *failed, size_t *bytes);
void lj_symbian_mcode_stats(size_t *committed, int *used_pages, int *max_pages);
int lj_symbian_set_vfp_runfast(int enable);
int lj_symbian_autotune(struct lua_State *L, int *out_free_ram_kb);

#ifdef __cplusplus
}
#endif

#endif /* LUAJIT_SYMBIAN_H */
