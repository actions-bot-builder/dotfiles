#include <common-qt/heap_footprint.h>

// <cstdlib> pulls in <features.h>, which is what defines __GLIBC__; without it
// the guard below would silently compile the glibc calls out.
#include <cstdlib>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace CommonUi {

namespace {
// Large enough that ordinary per-row allocations stay in the heap and small
// enough that the buffers of a scan or an image decode are mmap'd and freed.
constexpr int kMmapThreshold = 128 * 1024;
constexpr int kTrimThreshold = 128 * 1024;
}

void limitHeapArenas(int maxArenas) {
#if defined(__GLIBC__)
  if (maxArenas > 0) {
    mallopt(M_ARENA_MAX, maxArenas);
  }
  mallopt(M_MMAP_THRESHOLD, kMmapThreshold);
  mallopt(M_TRIM_THRESHOLD, kTrimThreshold);
#else
  (void)maxArenas;
#endif
}

void releaseFreeHeap() {
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
}

}
