#pragma once

namespace CommonUi {

/// Tightens the allocator so one-off loads give their memory back.
///
/// Two settings, both about what happens to memory that has been freed:
///
///  * `mmapThreshold` - blocks at least this large are served by mmap, so the
///    kernel gets them back the moment they are freed. Left to itself glibc
///    raises the threshold as it sees frees, and a library scan's temporary
///    buffers then stay resident in a heap that can never be returned because
///    live objects sit above them. Measured on a 616-track library: 212 MB
///    resident without it, 176 MB with it.
///  * `maxArenas` - glibc gives new threads heaps of their own (up to 8 per
///    core) and a page freed in one cannot serve another. An app with an audio
///    engine, an HTTP client and a thumbnail pool reaches that quickly. One
///    arena measured 2 MB lower than the default spread here; keeping it also
///    keeps the process's heap in a single place, which is what malloc_trim()
///    can act on.
///
/// Call before those threads are created. No-op off glibc.
void limitHeapArenas(int maxArenas = 1);

/// Returns free heap pages to the kernel.
///
/// A one-off load (a library scan, a big import) leaves its peak resident even
/// though the temporary buffers are gone, because the allocator only trims down
/// to its own threshold. Call it when such a load finishes. No-op off glibc.
void releaseFreeHeap();

}
