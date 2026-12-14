//! What the C++ program's mods loader (apps/larp/mods.h, the release's
//! apps/larp mods.rs) asks of the layer: its `mfg` and `slfg` modules, which
//! the release's program reaches as `larp_hle::mfg` and `larp_hle::slfg`.
//! Declared in `include/larp/ffi/gpu_rust_mods.h`.
//!
//! The pinned source has neither module: there is no card to unlock, no
//! Streamline, and the loaded flag is kept here.

#[cfg(feature = "release-src")]
use larp_gpu::{mfg, slfg};

#[cfg(not(feature = "release-src"))]
static EXTERNAL_LOADED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// `mfg::arch`: 0 Blackwell, 1 Ada, 2 AmpereTuring, 3 Other.
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_mfg_arch() -> u8 {
    #[cfg(feature = "release-src")]
    {
        match mfg::arch() {
            mfg::Arch::Blackwell => 0,
            mfg::Arch::Ada => 1,
            mfg::Arch::AmpereTuring => 2,
            mfg::Arch::Other => 3,
        }
    }
    #[cfg(not(feature = "release-src"))]
    {
        3
    }
}

/// `mfg::external_loaded`.
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_mfg_external_loaded() -> bool {
    #[cfg(feature = "release-src")]
    {
        mfg::external_loaded()
    }
    #[cfg(not(feature = "release-src"))]
    {
        EXTERNAL_LOADED.load(std::sync::atomic::Ordering::Acquire)
    }
}

/// `mfg::set_external_loaded`.
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_mfg_set_external_loaded(loaded: bool) {
    #[cfg(feature = "release-src")]
    {
        mfg::set_external_loaded(loaded);
    }
    #[cfg(not(feature = "release-src"))]
    {
        EXTERNAL_LOADED.store(loaded, std::sync::atomic::Ordering::Release);
    }
}

/// `slfg::find_runtime` as text: `(true, the folder)`, or `(false, the first
/// file missing and each folder it was looked for in, a line each)`.
fn find_runtime() -> (bool, Vec<u16>) {
    #[cfg(feature = "release-src")]
    {
        use std::os::windows::ffi::OsStrExt;
        match slfg::find_runtime() {
            Ok(dir) => (true, dir.as_os_str().encode_wide().collect()),
            Err(missing) => {
                let mut text: Vec<u16> = missing.file.encode_utf16().collect();
                for folder in &missing.searched {
                    text.push(u16::from(b'\n'));
                    text.extend(folder.as_os_str().encode_wide());
                }
                (false, text)
            }
        }
    }
    #[cfg(not(feature = "release-src"))]
    {
        (false, "sl.interposer.dll".encode_utf16().collect())
    }
}

/// `slfg::find_runtime` into `buf` (`cap` UTF-16 units, no terminator);
/// `found` says which of the two texts it is. Returns the text's whole
/// length, of which the first `min(length, cap)` units were written.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn larp_rs_slfg_find_runtime(buf: *mut u16, cap: usize, found: *mut bool) -> usize {
    let (ok, text) = find_runtime();
    if !found.is_null() {
        // SAFETY: the caller's flag.
        unsafe { *found = ok };
    }
    let n = text.len().min(cap);
    if !buf.is_null() && n != 0 {
        // SAFETY: the caller gave `cap` writable units at `buf`.
        unsafe { std::ptr::copy_nonoverlapping(text.as_ptr(), buf, n) };
    }
    text.len()
}

/// `slfg::prefer`.
#[unsafe(no_mangle)]
pub extern "C" fn larp_rs_slfg_prefer() {
    #[cfg(feature = "release-src")]
    slfg::prefer();
}
