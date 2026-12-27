//! Best-effort return of freed heap pages to the OS.
//!
//! The glibc allocator keeps freed pages in its arenas rather than handing them
//! back, so loading a large HDD index or running a broad search leaves the
//! process resident set high long after the buffers are gone. `malloc_trim`
//! gives those pages back. It never fails and is a no-op where unsupported.

pub fn release_memory() {
    rust_common::fs_util::trim_process_heap();
}
