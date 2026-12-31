/* Minimal mmap/munmap compatibility header for LuaJIT's bundled allocator
** (lj_alloc.c) on Symbian S60v3. Implemented in lj_symbian_alloc.cpp using
** process-local RChunk allocations.
*/
#ifndef LJ_SYMBIAN_SYS_MMAN_H
#define LJ_SYMBIAN_SYS_MMAN_H

#include <stddef.h>

#define PROT_NONE   0
#define PROT_READ   1
#define PROT_WRITE  2

#define MAP_SHARED  1
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20

#ifdef __cplusplus
extern "C" {
#endif

void *mmap(void *addr, size_t length, int prot, int flags, int fd, long offset);
int munmap(void *addr, size_t length);

#ifdef __cplusplus
}
#endif

#endif
