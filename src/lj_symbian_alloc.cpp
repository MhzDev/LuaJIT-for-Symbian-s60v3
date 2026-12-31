/*
** Symbian heap-region glue for LuaJIT's bundled allocator (lj_alloc.c).
**
** LuaJIT's built-in allocator is faster than the system malloc fallback
** (LUAJIT_USE_SYSMALLOC), but expects POSIX mmap/munmap. Symbian has no mmap;
** implement it with one process-local RChunk per mapped region. lj_alloc
** maps in 128 KB granularity chunks (and direct chunks for large objects) and
** unmaps the whole region on free, which maps cleanly onto RChunk lifetime.
*/

#include <e32std.h>
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>

static const int MAX_VMEM_AREAS = 1024;

struct LjVMemArea {
  RChunk chunk;
  TUint8 *base;
  size_t committed;
};

static LjVMemArea g_vmem_areas[MAX_VMEM_AREAS];
static int g_vmem_count = 0;
static int g_vmem_peak = 0;
static int g_vmem_failed = 0;
static size_t g_vmem_bytes = 0;
static RMutex g_vmem_mutex;
static int g_vmem_mutex_ready = 0;

static void vmem_lock() {
  if (!g_vmem_mutex_ready) {
    if (g_vmem_mutex.CreateLocal() == KErrNone) {
      g_vmem_mutex_ready = 1;
    }
  }
  if (g_vmem_mutex_ready) g_vmem_mutex.Wait();
}

static void vmem_unlock() {
  if (g_vmem_mutex_ready) g_vmem_mutex.Signal();
}

static int vmem_lower_bound(const TUint8 *addr) {
  int lo = 0;
  int hi = g_vmem_count;
  while (lo < hi) {
    int mid = lo + ((hi - lo) >> 1);
    if (g_vmem_areas[mid].base < addr) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

static int vmem_find_containing(const TUint8 *addr) {
  int idx = vmem_lower_bound(addr);
  if (idx < g_vmem_count && g_vmem_areas[idx].base == addr) return idx;
  if (idx > 0) {
    const LjVMemArea &prev = g_vmem_areas[idx - 1];
    if (addr >= prev.base && addr < prev.base + prev.committed) return idx - 1;
  }
  return -1;
}

static void *fail_mmap() {
  ++g_vmem_failed;
  return (void *)(~(size_t)0);
}

extern "C" void lj_symbian_alloc_stats(int *active, int *peak, int *failed, size_t *bytes) {
  vmem_lock();
  if (active) *active = g_vmem_count;
  if (peak) *peak = g_vmem_peak;
  if (failed) *failed = g_vmem_failed;
  if (bytes) *bytes = g_vmem_bytes;
  vmem_unlock();
}

extern "C" void *mmap(void *addr, size_t length, int prot, int flags, int fd, long offset) {
  (void)addr; (void)prot; (void)flags; (void)fd; (void)offset;
  vmem_lock();
  if (length == 0 || length > 0x7ffff000u || g_vmem_count >= MAX_VMEM_AREAS) {
    void *r = fail_mmap();
    vmem_unlock();
    return r;
  }
  TInt want = (TInt)((length + 0xfffu) & ~(size_t)0xfffu);
  RChunk chunk;
  TInt err = chunk.CreateLocal(want, want, EOwnerProcess);
  if (err != KErrNone) {
    void *r = fail_mmap();
    vmem_unlock();
    return r;
  }
  TUint8 *base = (TUint8 *)chunk.Base();
  if (base == 0) {
    chunk.Close();
    void *r = fail_mmap();
    vmem_unlock();
    return r;
  }
  /* EKA2 RChunk::CreateLocal already returns zero-filled pages.
  ** Keep g_vmem_areas sorted ascending by base for O(log N) lookups and
  ** coalesced multi-chunk munmap() without any RHeap allocations. */
  int ins = vmem_lower_bound(base);
  for (int i = g_vmem_count; i > ins; --i) {
    g_vmem_areas[i] = g_vmem_areas[i - 1];
  }
  g_vmem_areas[ins].chunk = chunk;
  g_vmem_areas[ins].base = base;
  g_vmem_areas[ins].committed = (size_t)want;
  ++g_vmem_count;
  if (g_vmem_count > g_vmem_peak) g_vmem_peak = g_vmem_count;
  g_vmem_bytes += (size_t)want;
  vmem_unlock();
  return (void *)base;
}

extern "C" int munmap(void *addr, size_t length) {
  if (!addr || length == 0) return -1;
  vmem_lock();
  size_t remaining = (length <= 0x7ffff000u)
      ? ((length + 0xfffu) & ~(size_t)0xfffu) : length;
  TUint8 *cur = (TUint8 *)addr;
  int unmapped_any = 0;
  /* Supports whole-chunk unmaps (including coalesced adjacent RChunks) and
  ** partial tail shrinks via RChunk::Adjust(). */
  while (remaining > 0) {
    int idx = vmem_find_containing(cur);
    if (idx < 0) break;
    LjVMemArea &area = g_vmem_areas[idx];
    if (cur == area.base && remaining >= area.committed) {
      size_t sz = area.committed;
      area.chunk.Close();
      for (int i = idx; i < g_vmem_count - 1; ++i) {
        g_vmem_areas[i] = g_vmem_areas[i + 1];
      }
      --g_vmem_count;
      g_vmem_areas[g_vmem_count].chunk = RChunk();
      g_vmem_areas[g_vmem_count].base = 0;
      g_vmem_areas[g_vmem_count].committed = 0;
      if (g_vmem_bytes >= sz) g_vmem_bytes -= sz;
      else g_vmem_bytes = 0;
      cur += sz;
      remaining -= sz;
      unmapped_any = 1;
    } else if (cur > area.base && (size_t)(cur - area.base) + remaining == area.committed) {
      size_t new_sz = (size_t)(cur - area.base);
      if (area.chunk.Adjust((TInt)new_sz) == KErrNone) {
        size_t freed = area.committed - new_sz;
        area.committed = new_sz;
        if (g_vmem_bytes >= freed) g_vmem_bytes -= freed;
        else g_vmem_bytes = 0;
        remaining = 0;
        unmapped_any = 1;
      }
      break;
    } else {
      break;
    }
  }
  vmem_unlock();
  return (unmapped_any && remaining == 0) ? 0 : -1;
}
