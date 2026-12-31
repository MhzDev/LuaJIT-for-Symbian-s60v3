/*
** Symbian executable-memory glue for LuaJIT's mcode allocator.
**
** LuaJIT on POSIX uses mmap/mprotect; Symbian has neither. S60v3's EKA2 SDK
** exposes RChunk::CreateLocalCode() for executable chunks and
** User::IMB_Range() to flush the instruction cache after writing code.
**
** Uses a single contiguous executable RChunk arena (2 MB max, 512 x 4 KB
** pages) so all JIT machine code stays well within ARM's +-32 MB relative
** branch range. The chunk stays RWX for its lifetime: Symbian has no cheap
** mprotect and LUAJIT_SECURITY_MCODE=0 is used for this target.
*/

#include <e32std.h>
#include <stddef.h>
#include <stdlib.h>

static const size_t MCODE_PAGE_SIZE = 4096u;
static const int MCODE_ARENA_PAGES = 512; /* 2 MB */
static const size_t MCODE_ARENA_MAX = (size_t)MCODE_ARENA_PAGES * MCODE_PAGE_SIZE;

static RChunk g_arena;
static TUint8 *g_arena_base = 0;
static size_t g_committed = 0;
static int g_arena_open = 0;
static unsigned int g_page_bitmap[MCODE_ARENA_PAGES / 32]; /* 512 bits = 64 bytes */
static RMutex g_mcode_mutex;
static int g_mcode_mutex_ready = 0;

static void mcode_lock() {
  if (!g_mcode_mutex_ready) {
    if (g_mcode_mutex.CreateLocal() == KErrNone) {
      g_mcode_mutex_ready = 1;
    }
  }
  if (g_mcode_mutex_ready) g_mcode_mutex.Wait();
}

static void mcode_unlock() {
  if (g_mcode_mutex_ready) g_mcode_mutex.Signal();
}

static int page_is_used(int page) {
  return (g_page_bitmap[page >> 5] >> (page & 31)) & 1u;
}

static void page_set_used(int page, int used) {
  unsigned int mask = 1u << (page & 31);
  if (used) g_page_bitmap[page >> 5] |= mask;
  else g_page_bitmap[page >> 5] &= ~mask;
}

extern "C" void lj_symbian_mcode_stats(size_t *committed, int *used_pages, int *max_pages) {
  mcode_lock();
  if (committed) *committed = g_committed;
  if (used_pages) {
    int used = 0;
    if (g_arena_open) {
      for (int i = 0; i < MCODE_ARENA_PAGES; ++i) {
        if (page_is_used(i)) ++used;
      }
    }
    *used_pages = used;
  }
  if (max_pages) *max_pages = MCODE_ARENA_PAGES;
  mcode_unlock();
}

extern "C" void *lj_symbian_mcode_alloc(size_t sz, int prot) {
  (void)prot;
  if (sz == 0 || sz > MCODE_ARENA_MAX) return 0;
  /* Round up to 4 KB pages. */
  size_t want = (sz + (MCODE_PAGE_SIZE - 1u)) & ~(MCODE_PAGE_SIZE - 1u);
  int pages = (int)(want >> 12);
  if (pages <= 0 || pages > MCODE_ARENA_PAGES) return 0;

  mcode_lock();
  if (!g_arena_open) {
    TInt err = g_arena.CreateLocalCode((TInt)want, (TInt)MCODE_ARENA_MAX, EOwnerProcess);
    if (err != KErrNone) {
      mcode_unlock();
      return 0;
    }
    TUint8 *base = (TUint8 *)g_arena.Base();
    if (base == 0) {
      g_arena.Close();
      g_arena = RChunk();
      mcode_unlock();
      return 0;
    }
    g_arena_base = base;
    g_committed = want;
    g_arena_open = 1;
    for (int i = 0; i < MCODE_ARENA_PAGES / 32; ++i) g_page_bitmap[i] = 0;
  }

  /* First-fit contiguous run of free pages. */
  int start_page = -1;
  int run = 0;
  for (int i = 0; i < MCODE_ARENA_PAGES; ++i) {
    if (!page_is_used(i)) {
      if (run == 0) start_page = i;
      ++run;
      if (run == pages) break;
    } else {
      start_page = -1;
      run = 0;
    }
  }
  if (run < pages || start_page < 0) {
    mcode_unlock();
    return 0;
  }

  size_t end_bytes = ((size_t)(start_page + pages)) << 12;
  if (end_bytes > g_committed) {
    TInt err = g_arena.Adjust((TInt)end_bytes);
    if (err != KErrNone) {
      mcode_unlock();
      return 0;
    }
    g_committed = end_bytes;
  }

  for (int i = 0; i < pages; ++i) {
    page_set_used(start_page + i, 1);
  }
  void *res = (void *)(g_arena_base + ((size_t)start_page << 12));
  mcode_unlock();
  return res;
}

extern "C" void lj_symbian_mcode_free(void *p, size_t sz) {
  if (!p || sz == 0) return;
  mcode_lock();
  if (!g_arena_open) {
    mcode_unlock();
    return;
  }
  TUint8 *addr = (TUint8 *)p;
  if (addr < g_arena_base || addr >= g_arena_base + MCODE_ARENA_MAX) {
    mcode_unlock();
    return;
  }

  size_t offset = (size_t)(addr - g_arena_base);
  int start_page = (int)(offset >> 12);
  size_t want = (sz + (MCODE_PAGE_SIZE - 1u)) & ~(MCODE_PAGE_SIZE - 1u);
  int pages = (int)(want >> 12);
  if (start_page + pages > MCODE_ARENA_PAGES) {
    pages = MCODE_ARENA_PAGES - start_page;
  }

  for (int i = 0; i < pages; ++i) {
    page_set_used(start_page + i, 0);
  }

  int high_page = 0;
  for (int i = MCODE_ARENA_PAGES - 1; i >= 0; --i) {
    if (page_is_used(i)) {
      high_page = i + 1;
      break;
    }
  }

  if (high_page == 0) {
    g_arena.Close();
    g_arena = RChunk();
    g_arena_base = 0;
    g_committed = 0;
    g_arena_open = 0;
  } else {
    size_t needed = ((size_t)high_page) << 12;
    if (needed < g_committed) {
      if (g_arena.Adjust((TInt)needed) == KErrNone) {
        g_committed = needed;
      }
    }
  }
  mcode_unlock();
}

extern "C" int lj_symbian_mcode_setprot(void *p, size_t sz, int prot) {
  (void)p; (void)sz; (void)prot;
  return 0;
}

extern "C" void lj_symbian_mcode_sync(void *start, void *end) {
  if (start && end && (TUint8 *)end > (TUint8 *)start) {
    TUint8 *s = (TUint8 *)start;
    TUint8 *e = (TUint8 *)end;
    TUint sa = ((TUint)(size_t)s) & ~(TUint)31u;
    TUint ea = (((TUint)(size_t)e) + 31u) & ~(TUint)31u;
    if (ea > sa) User::IMB_Range((void *)sa, (void *)ea);
  }
}

/* Stage 0 feasibility probe: allocate executable memory through the same
** RChunk::CreateLocalCode path LuaJIT will use, write a tiny ARM function
** (mov r0, #42; bx lr), flush I-cache and call it. Returns 42 on success,
** negative on allocation failure. Safe to call repeatedly.
*/
extern "C" int lj_symbian_mcode_selftest(void) {
  void *mem = lj_symbian_mcode_alloc(4096, 2 /* RWX */);
  if (!mem) return -1;
  volatile unsigned int *code = (volatile unsigned int *)mem;
  code[0] = 0xE3A0002Au;  /* mov r0, #42 */
  code[1] = 0xE12FFF1Eu;  /* bx lr */
  lj_symbian_mcode_sync(mem, (void *)((TUint8 *)mem + 8));
  typedef int (*ProbeFn)(void);
  ProbeFn fn = (ProbeFn)mem;
  int result = fn();
  lj_symbian_mcode_free(mem, 4096);
  return result == 42 ? 42 : -2;
}
