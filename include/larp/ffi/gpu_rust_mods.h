/* What the program's mods loader (apps/larp/mods.h, the release's mods.rs) asks of the Rust GPU layer:
 * the layer's `mfg` and `slfg` modules as the release's `larp_hle::mfg` and `larp_hle::slfg` give them
 * (ffi/larp-gpu-ffi/src/mods.rs; conventions as larp/ffi/gpu_rust.h). Kept in step by hand.
 *
 * With the pinned source (ref/src), which has neither module: no card to unlock (3), no Streamline, and
 * the loaded flag is kept by the library itself.
 */
#ifndef LARP_FFI_GPU_RUST_MODS_H
#define LARP_FFI_GPU_RUST_MODS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* mfg::arch: 0 Blackwell, 1 Ada, 2 AmpereTuring, 3 Other. Asks DXGI at its first call. */
uint8_t larp_rs_mfg_arch(void);
/* mfg::external_loaded, mfg::set_external_loaded: whether an external MFG Unlocker DLL was loaded. */
bool larp_rs_mfg_external_loaded(void);
void larp_rs_mfg_set_external_loaded(bool loaded);

/* slfg::find_runtime, as UTF-16 text into buf (cap units, no terminator). *found true: Streamline's
 * folder. *found false: the first file missing, then each folder it was looked for in, '\n' between.
 * Returns the text's whole length, of which the first min(length, cap) units were written. */
size_t larp_rs_slfg_find_runtime(uint16_t* buf, size_t cap, bool* found);
/* slfg::prefer: the Streamline backend without LARP_FG_BACKEND. Before the host device is made. */
void larp_rs_slfg_prefer(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* LARP_FFI_GPU_RUST_MODS_H */
