//! The heap of this library's Rust allocations, and the same heap for the
//! C++ side (`larp_rs_alloc`, `larp_rs_free`).
//!
//! The released `larp.exe` has mimalloc as its global allocator (its
//! `apps/larp/src/main.rs`): the translator and the recording threads
//! allocate small blocks all the time, and on the process heap they queue on
//! its locks. This library is that layer inside a C++ program, which has no
//! Rust `main`, so the allocator is set here (the crate feature `mimalloc`,
//! on by default).
//!
//! `LARP_SYSTEM_HEAP=1` (anything but empty or `0`) keeps the process heap,
//! for a comparison of the two. It is read once, at the first allocation,
//! with a call that allocates nothing, and never again: a block is freed by
//! the heap that made it.
//!
//! mimalloc is built without its `malloc` override: the C++ runtime's
//! `malloc` and `new` stay the CRT's. What the C++ side wants from this heap
//! it asks for by name, with the two functions below (the title's default
//! heap, which the released program also takes from its global allocator).

use std::ffi::c_void;
use std::sync::atomic::{AtomicU8, Ordering};

const UNKNOWN: u8 = 0;
/// mimalloc (`larp_rs_heap` returns 1).
#[cfg_attr(not(feature = "mimalloc"), allow(dead_code))]
const MIMALLOC: u8 = 1;
/// The process heap (2).
const SYSTEM: u8 = 2;

static WHICH: AtomicU8 = AtomicU8::new(UNKNOWN);

/// Whether a value of `LARP_SYSTEM_HEAP` asks for the system heap.
#[cfg_attr(not(feature = "mimalloc"), allow(dead_code))]
fn system_asked(value: &[u16]) -> bool {
    let is_space = |c: &u16| *c == b' ' as u16 || *c == b'\t' as u16;
    let from = value.iter().position(|c| !is_space(c)).unwrap_or(value.len());
    let to = value.iter().rposition(|c| !is_space(c)).map_or(from, |i| i + 1);
    let value = &value[from..to];
    !value.is_empty() && value != [b'0' as u16]
}

#[cfg(feature = "mimalloc")]
fn which() -> u8 {
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetEnvironmentVariableW(name: *const u16, buffer: *mut u16, size: u32) -> u32;
    }
    const NAME: [u16; 17] = {
        let text = b"LARP_SYSTEM_HEAP\0";
        let mut wide = [0u16; 17];
        let mut i = 0;
        while i < 17 {
            wide[i] = text[i] as u16;
            i += 1;
        }
        wide
    };
    match WHICH.load(Ordering::Relaxed) {
        UNKNOWN => {
            let mut value = [0u16; 16];
            // SAFETY: a terminated name and a buffer of the size given. Nothing is allocated.
            let n = unsafe { GetEnvironmentVariableW(NAME.as_ptr(), value.as_mut_ptr(), value.len() as u32) } as usize;
            // 0: not set (or empty). More than the buffer: a longer text, which is not `0`.
            let which = if n == 0 {
                MIMALLOC
            } else if n >= value.len() || system_asked(&value[..n]) {
                SYSTEM
            } else {
                MIMALLOC
            };
            // Two threads at once read the same variable and store the same answer.
            WHICH.store(which, Ordering::Relaxed);
            which
        }
        which => which,
    }
}

#[cfg(not(feature = "mimalloc"))]
fn which() -> u8 {
    WHICH.store(SYSTEM, Ordering::Relaxed);
    SYSTEM
}

#[cfg(feature = "mimalloc")]
mod global {
    use std::alloc::{GlobalAlloc, Layout, System};

    use super::{MIMALLOC, which};

    /// mimalloc, or the process heap with `LARP_SYSTEM_HEAP=1`.
    pub(super) struct Heap;

    // SAFETY: each call goes to one of two allocators that keep the contract, and `which` gives the
    // same answer for the life of the process, so a block returns to the allocator it came from.
    unsafe impl GlobalAlloc for Heap {
        unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
            // SAFETY: the caller's contract, passed on.
            unsafe { if which() == MIMALLOC { mimalloc::MiMalloc.alloc(layout) } else { System.alloc(layout) } }
        }

        unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
            // SAFETY: as above.
            unsafe {
                if which() == MIMALLOC { mimalloc::MiMalloc.dealloc(ptr, layout) } else { System.dealloc(ptr, layout) }
            }
        }

        unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
            // SAFETY: as above.
            unsafe {
                if which() == MIMALLOC { mimalloc::MiMalloc.alloc_zeroed(layout) } else { System.alloc_zeroed(layout) }
            }
        }

        unsafe fn realloc(&self, ptr: *mut u8, layout: Layout, new_size: usize) -> *mut u8 {
            // SAFETY: as above.
            unsafe {
                if which() == MIMALLOC {
                    mimalloc::MiMalloc.realloc(ptr, layout, new_size)
                } else {
                    System.realloc(ptr, layout, new_size)
                }
            }
        }
    }

    #[global_allocator]
    static HEAP: Heap = Heap;
}

/// Which heap serves this library and `larp_rs_alloc`: 1 mimalloc, 2 the
/// system's (`LARP_SYSTEM_HEAP=1`, or a build without the feature).
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_heap() -> u8 {
    which()
}

/// `std::alloc::alloc` of this library's global allocator, as the released
/// program's `XMemAllocDefault` calls it: `size` bytes (more than 0) aligned
/// to `align` (a power of two), not zeroed. Null if it cannot be had or the
/// layout is refused. Freed with `larp_rs_free` and the same two numbers.
/// Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_alloc(size: usize, align: usize) -> *mut c_void {
    match std::alloc::Layout::from_size_align(size, align) {
        // SAFETY: a layout of more than 0 bytes.
        Ok(layout) if size != 0 => unsafe { std::alloc::alloc(layout).cast() },
        _ => std::ptr::null_mut(),
    }
}

/// `std::alloc::dealloc`: frees a block of `larp_rs_alloc`. Null is allowed.
/// Any thread.
///
/// # Safety
/// `block` is null, or came from `larp_rs_alloc(size, align)` with these two
/// numbers and was not freed since.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn larp_rs_free(block: *mut c_void, size: usize, align: usize) {
    if block.is_null() {
        return;
    }
    // SAFETY: the layout `larp_rs_alloc` accepted for this block, by the caller's contract.
    unsafe { std::alloc::dealloc(block.cast(), std::alloc::Layout::from_size_align_unchecked(size, align)) };
}

#[cfg(test)]
mod tests {
    use super::system_asked;

    fn wide(text: &str) -> Vec<u16> {
        text.encode_utf16().collect()
    }

    #[test]
    fn the_system_heap_is_asked_for_by_anything_but_empty_or_zero() {
        assert!(system_asked(&wide("1")));
        assert!(system_asked(&wide(" on ")));
        assert!(!system_asked(&wide("")));
        assert!(!system_asked(&wide("0")));
        assert!(!system_asked(&wide(" 0\t")));
        assert!(!system_asked(&wide("  ")));
    }
}
