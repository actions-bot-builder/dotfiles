//go:build linux && cgo

package main

/*
#include <malloc.h>
#include <stdlib.h>

static void commonuiConfigureAllocator(void) {
#ifdef M_ARENA_MAX
    mallopt(M_ARENA_MAX, 1);
#endif
#ifdef M_MMAP_THRESHOLD
    mallopt(M_MMAP_THRESHOLD, 131072);
#endif
#ifdef M_TRIM_THRESHOLD
    mallopt(M_TRIM_THRESHOLD, 131072);
#endif
}

static void commonuiTrimAllocator(void) {
    malloc_trim(0);
}
*/
import "C"

import "runtime/debug"

func configurePlatformMemory() {
	// Match CommonUi::limitHeapArenas() and tighten Go GC so freed pages are
	// returned to the kernel instead of pinning peak RSS.
	debug.SetGCPercent(50)
	C.commonuiConfigureAllocator()
}

func trimPlatformMemory() {
	debug.FreeOSMemory()
	C.commonuiTrimAllocator()
}
