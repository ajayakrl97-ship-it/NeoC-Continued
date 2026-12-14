/* The Rust GPU layer's functions for the app's title hooks whose arguments
 * are structures (apps/larp hooks.cpp, pieces.cpp, copyback.cpp): the C
 * layouts of the layer's argument types and the functions that take them.
 * The last block of ffi/larp-gpu-ffi/src/lib.rs; kept in step by hand.
 * Conventions as larp/ffi/gpu_rust.h.
 */
#ifndef LARP_FFI_GPU_RUST_HOOKS_H
#define LARP_FFI_GPU_RUST_HOOKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* pager::Title: addresses in the title's image. */
typedef struct larp_rs_pager_title_t {
  uintptr_t lock, lock_fn, unlock_fn;
  uintptr_t used, budget, starved, peak;
  uintptr_t categories;
} larp_rs_pager_title_t;
/* pager::install: has_budget + budget stand for the Option. */
void larp_rs_pager_install(const larp_rs_pager_title_t* title, bool (*in_flight)(uintptr_t at, size_t len),
                           bool has_budget, uint64_t budget);

/* streamed::Windows. */
typedef struct larp_rs_windows_t {
  uintptr_t cpu;
  size_t size;
  uintptr_t gpu;
} larp_rs_windows_t;
/* streamed::placed: chunks is count pairs {destination, size}. */
void larp_rs_streamed_placed(larp_rs_windows_t windows, const uintptr_t (*chunks)[2], size_t count);
void larp_rs_streamed_filled(larp_rs_windows_t windows, uintptr_t memory, size_t len);
/* streamed::released: in_map false for Release::Chunk, true for InMap. */
void larp_rs_streamed_released(larp_rs_windows_t windows, uintptr_t title, size_t size, bool in_map);

/* wcheap::Resource. */
typedef struct larp_rs_wcheap_resource_t {
  uintptr_t memory;
  size_t len;
  uint16_t mem_flags;
  uint16_t bind;
} larp_rs_wcheap_resource_t;
/* wcheap::Lock: has_resource + resource stand for the Option. */
typedef struct larp_rs_wcheap_lock_t {
  uintptr_t ptr;
  size_t size;
  larp_rs_wcheap_resource_t resource;
  uint8_t mode;
  bool has_resource;
} larp_rs_wcheap_lock_t;
void larp_rs_wcheap_created(larp_rs_wcheap_resource_t resource, bool initial_data);
void larp_rs_wcheap_created_borrowed(larp_rs_wcheap_resource_t resource);
void larp_rs_wcheap_buffer_releasing(larp_rs_wcheap_resource_t resource);
void larp_rs_wcheap_locked(const larp_rs_wcheap_lock_t* lock);
void larp_rs_wcheap_unlocking(const larp_rs_wcheap_lock_t* lock);

/* texevents::video_skipped: 0 NoTextures, 1 NotPlaying, 2 SetIndex. */
void larp_rs_texevents_video_skipped(uint8_t why);
typedef struct larp_rs_video_plane_t {
  uintptr_t at;
  uint32_t plane;
} larp_rs_video_plane_t;
void larp_rs_texevents_video_written(larp_rs_windows_t windows, uintptr_t player, uint32_t set,
                                     const larp_rs_video_plane_t* planes, size_t count);

/* dlssfg::Camera. */
typedef struct larp_rs_camera_t {
  float matrix[4][4];
  float near_plane, far_plane, fov_degrees, aspect;
} larp_rs_camera_t;
/* dlssfg::set_camera_source: source fills *out and returns true, or returns
 * false for None. First call wins. */
void larp_rs_dlssfg_set_camera_source(bool (*source)(larp_rs_camera_t* out));

/* The Neo RR project (patches/rust/rr/0312), rrbridge::set_targets_hook: called when a draw's
 * targets are set with six colour targets and depth: the host list, how many colour targets had a host
 * copy (up to 8), the title resources, host textures and view DXGI formats (8 entries each), the depth
 * target's title resource and host texture. On the threads that record. First call wins. */
typedef void (*larp_rs_rr_targets_hook_t)(void* list, uint32_t count, const uintptr_t* title, void* const* host,
                                          const uint32_t* formats, uintptr_t depth_title, void* depth_host);
void larp_rs_rr_set_targets_hook(larp_rs_rr_targets_hook_t hook);
/* The Neo RR project (patches/rust/rr/0313), rrbridge::Watch: a compute program (shader hash) and up to
 * 8 views to resolve when it is dispatched, each {root parameter, dword in its table}. */
typedef struct larp_rs_rr_watch_t {
  uint64_t hash;
  uint32_t count;
  uint32_t views[8][2];
} larp_rs_rr_watch_t;
/* Called right after a watched program's dispatch: the host list, its hash, how many views, their title
 * resources and host textures (0 / NULL where none). Return true if work of the hook's own was recorded
 * on the list (the title then sets its state again). First call wins. */
typedef bool (*larp_rs_rr_dispatch_hook_t)(void* list, uint64_t hash, uint32_t count, const uintptr_t* title,
                                           void* const* host, const uint64_t* ranges);
/* (patches/rust/rr/0314) `ranges`: two numbers a view, the title memory a buffer or constant-buffer view
 * covers (address, length; 0, 0 for none). */
void larp_rs_rr_set_dispatch_hook(larp_rs_rr_dispatch_hook_t hook, const larp_rs_rr_watch_t* watches,
                                  size_t count);
/* rrbridge::copy_title (patches/rust/rr/0314), only inside a hook's call: copies title texture `title` into
 * `dst` (same size and format, resting in legacy state `dst_state`) on that list. False if it could not. */
bool larp_rs_rr_copy_title(uintptr_t title, void* dst, uint32_t dst_state);
/* rrbridge::read_title: `len` bytes of title memory at `at` into `out`, if committed. */
bool larp_rs_rr_read_title(uint64_t at, uint8_t* out, size_t len);
/* rrbridge::Upscale (patches/rust/rr/0315): the upscale dispatch as the upscale hook gets it. */
typedef struct larp_rs_rr_upscale_t {
  void* colour;
  void* depth;
  void* vectors;
  void* output;
  uintptr_t title_colour, title_depth, title_vectors;
  uint32_t render[2];
  float vectors_scale[2];
  float planes[2];
  float fov;
  uint32_t depth_inverted;
  uint32_t reset;
} larp_rs_rr_upscale_t;
/* Called right before DLSS evaluates, on its host list; true if work of the hook's own was recorded. */
typedef bool (*larp_rs_rr_upscale_hook_t)(void* list, const larp_rs_rr_upscale_t* upscale);
void larp_rs_rr_set_upscale_hook(larp_rs_rr_upscale_hook_t hook);
/* Only inside a hook's call: title texture `title`'s host texture, made shader-readable on that list. */
void* larp_rs_rr_readable(uintptr_t title);
/* A texture of the C++ module's at render size, its guides as tiles, for the debug view "guides". */
void larp_rs_rr_set_guides_view(void* texture);
/* rrbridge::Guides (patches/rust/rr/0316): Ray Reconstruction's guides for one evaluation (textures in a
 * shader-resource state; before_transparency may be NULL) and the camera, row-major, row vectors. */
typedef struct larp_rs_rr_guides_t {
  void* diffuse;
  void* specular;
  void* normal_roughness;
  void* hit_distance;
  void* specular_vectors;
  void* reactive;
  void* before_transparency;
  float world_to_view[4][4];
  float view_to_clip[4][4];
} larp_rs_rr_guides_t;
/* Only inside the upscale hook's call: the guides for the evaluation right after it. */
void larp_rs_rr_give_guides(const larp_rs_rr_guides_t* guides);
/* rrbridge::ask_ray_reconstruction (patches/rust/rr/0319): the settings' ray_reconstruction; `has` false is
 * the option's default (on). Takes effect at the next DLSS dispatch. */
void larp_rs_rr_ask(bool has, bool on);
/* rrbridge::guides_shown (patches/rust/rr/0342): whether the F11 view shows the C++ module's guides. */
bool larp_rs_rr_guides_shown(void);
/* rrbridge::set_hit_view: a texture of the C++ module's, in the unordered access state and alive for the
 * run, for the debug view "hit distance" (NULL: none). */
void larp_rs_rr_set_hit_view(void* texture);

/* copyback::buffers. A Result: true with the value in *out, or false with
 * the error's text in err (its whole length in *err_len).
 * which: 0 RegionMap, 1 QueryTarget, 2 WaterTarget, 3 Item, 4 ReadMap. */
bool larp_rs_copyback_texture_buffer(uintptr_t resource, uint8_t which, uintptr_t* out, uint8_t* err, size_t cap,
                                     size_t* err_len);
bool larp_rs_copyback_card_written(uintptr_t resource);
/* texevents::zeroed (Neo RR, rr patch 0301): a water target's console memory zeroed and sent to its
 * host copy; true with the bytes zeroed in *out, else false with why in err. */
bool larp_rs_texevents_zeroed(uintptr_t resource, uintptr_t* out, uint8_t* err, size_t cap, size_t* err_len);
bool larp_rs_copyback_item_block(uintptr_t resource, uint32_t level, uint32_t slice, uint32_t pitch, uint32_t size,
                                 uintptr_t* out, uint8_t* err, size_t cap, size_t* err_len);
bool larp_rs_copyback_item_copy(uintptr_t list, uintptr_t block);
bool larp_rs_copyback_item_free(uintptr_t block);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* LARP_FFI_GPU_RUST_HOOKS_H */
