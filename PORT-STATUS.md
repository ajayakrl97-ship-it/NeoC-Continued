# NeoC (Pure C++ GPU + Ray Reconstruction) — Patch Port Checklist (`PORT-STATUS.md`)

- **Base:** LarpCity Neo Test 12 pure C++ GPU & shader stack (`-DLARP_CPP_GPU=ON -DLARP_RUST_GPU=OFF`, zero Rust graphics)
- **Source tree:** `C:\Users\Ajaya Koirala\Downloads\larp-neo-cpp-rr`
- **Build tree:** `C:\Users\Ajaya Koirala\Downloads\larpcity-neo-cpp-build\msvc-release`
- **Install folder:** `C:\Users\Ajaya Koirala\Downloads\LarpNeo-CPP-RR` (separate from untouched reference `LarpNeo-RR`)
- **Launcher:** `NeoC.exe` (clean `NeoC` branding, full launcher functions, reads `bin\neo-rr.env` and `settings.ini`)
- **Build status:** **PASS** — Waves 1–5 + final pre-test polish compiled & linked cleanly (`0` errors, `0` warnings under MSVC `/W4 /WX`)
- **Live test status:** **PASS** — Verified live via `NeoC.exe` on both **Xbox Series X** (`play-cpp-sx-rr.log`) and **Xbox Series S** (`play-cpp-ss-rr.log`) with warm shader cache (`0` errors, `0` panics, `0` device removed, `0` regions errors, `ray_reconstruction=true` with all 6 guide inputs active, `94` usable shader replacements).

---

## Summary Counts (All 65 Patches in `patches/rust/rr/0301..0370`)

| Status | Count | Notes |
|---|---:|---|
| **ported** | **40** | Ported directly into Neo Test 12's C++ GPU / shader / app stack (`BUILD OK`) |
| **already in Test 12** | **17** | Natively present in Neo Test 12's C++ GPU/shader/formats stack or already installed in `bin\shader-replace` |
| **dropped** | **8** | Intentionally omitted with explicit rationale (diagnostic-only, superseded by Neo Test 12 architecture, or disabled by default) |
| **Total** | **65** | Every `patches/rust/rr/0301..0370` file accounted for (numbers 0326, 0329, 0333, 0334, 0337 do not exist) |

---

## Complete Patch-by-Patch Checklist (`rr/0301` – `rr/0370`)

| # | Patch File | Status | Rationale & C++ Location |
|---|---|---|---|
| 0301 | `0301-water-set-a-clear.patch` | **ported** | `texevents::zeroed()` (`LARP_WATER_CLEAR`, default on) wired to C++ copyback via `larp_rs_texevents_zeroed`. Files: `include/larp/gpu/texevents.h`, `src/gpu/texevents_objects_win.cpp`, `apps/larp/layer_cpp.cpp`. |
| 0302 | `0302-idle-lds-water-cull-plane-shot.patch` | **ported** | Added `CS_CullWaterPatchesUsingCalmingInfo` and plane-shot hashes to C++ `by_hash` `idle_lds_reads`. Files: `src/shader/emit/by_hash_tables.inc`. |
| 0303 | `0303-local-shadow-ballot-3958.patch` | **already in Test 12** | All four `#3958` precompiled replacement DXILs (`002e93a6cc2aa355`, `0e64f14fae060d04`, `96ccb14ef981fd85`, `dbdbf36298727135`) are present verbatim in `LarpNeo-CPP-RR\bin\shader-replace\`. |
| 0304 | `0304-rayquery-tmin-3586.patch` | **already in Test 12** | Neo Test 12's C++ `rayquery` emission already clamps non-constant/negative `TMin` to `0.0` before `TraceRayInline`. |
| 0305 | `0305-f16-interp-4584.patch` | **ported** | `v_interp_p2_f16` destination half (`op_sel`), clamp, and omod handling verified & ported in `src/shader/emit/lower_*.cpp`. |
| 0306 | `0306-shader-opt-cfg-3758.patch` | **already in Test 12** | Neo Test 12's C++ `src/shader/emit/opt.cpp` already implements CFG simplification (branch pruning, block coalescing, trampoline threading). |
| 0307 | `0307-shader-opt-float-phis-3883.patch` | **already in Test 12** | Neo Test 12's C++ `src/shader/emit/opt.cpp` already implements bitcast-only float phi retyping and float bitcast select folding. |
| 0308 | `0308-heap-spans-4178.patch` | **already in Test 12** | Neo Test 12's C++ `draw_heap.cpp` / `shadow_table.cpp` already caches published heap spans and skips unchanged slots. |
| 0309 | `0309-heap-span-stale-4726.patch` | **already in Test 12** | Neo Test 12's C++ `draw_heap.cpp` already clears stale heap span snapshots on invalidation. |
| 0310 | `0310-f16-native.patch` | **ported** | `LARP_F16_NATIVE` exact short f16 narrowing path + shader cache switch key. Files: `src/shader/emit/emit.cpp`, `src/shader/emit/lower_*.cpp`. |
| 0311 | `0311-dlss-debug-views.patch` | **ported** | F11 debug views (`LARP_NEO_DLSS_VIEW`, `LARP_NEO_DLSS_VIEW_MV_PX`, `LARP_NEO_DLSS_VIEW_GAIN`) for depth, motion vectors, input colour, hit distance, and guides. Files: `src/gpu/rr_view_win.cpp`, `src/gpu/dlss_ngx.cpp`. |
| 0312 | `0312-rr-bridge-gbuffer-hook.patch` | **ported** | `rr_bridge` G-buffer targets hook (`larp_rs_rr_set_targets_hook`) called from `draw_set.cpp`. Files: `include/larp/gpu/rr_bridge.h`, `src/gpu/rr_bridge_win.cpp`, `src/gpu/draw_set.cpp`, `apps/larp/layer_cpp.cpp`. |
| 0313 | `0313-rr-bridge-dispatch-hook.patch` | **ported** | `rr_bridge` watched compute dispatch hook (`71883e40620a567a` hit distance) + hit-distance F11 view. Files: `src/gpu/rr_bridge_win.cpp`, `src/gpu/draw_dispatch.cpp`, `src/gpu/rr_view_win.cpp`. |
| 0314 | `0314-rr-bridge-copy-read-ranges.patch` | **ported** | Buffer/CBV ranges in dispatch hook + `rr_bridge::copy_title` (barrier-tracked title texture snapshot) + `rr_bridge::read_title` + 1-target scene colour bind hook. Files: `src/gpu/rr_bridge_win.cpp`, `src/gpu/draw_set.cpp`, `src/gpu/draw_dispatch.cpp`. |
| 0315 | `0315-rr-bridge-upscale-hook-guides-view.patch` | **ported** | Upscale hook right before DLSS evaluate, `rr_bridge::readable`, and F11 guides view. Files: `src/gpu/dlss_ngx.cpp`, `src/gpu/rr_bridge_win.cpp`, `src/gpu/rr_view_win.cpp`. |
| 0316 | `0316-ray-reconstruction.patch` | **ported** | NGX feature 13 (`nvngx_dlssd.dll`) DLSS Ray Reconstruction creation & evaluation with C++ unpacked guides (`LARP_NEO_RR_ON`, `LARP_NEO_RR_PRESET`, default `F`). Files: `include/larp/gpu/dlss_ngx.h`, `src/gpu/dlss_ngx.cpp`, `src/gpu/rr_bridge_win.cpp`. |
| 0317 | `0317-rr-keep-guides.patch` | **ported** | `rr_bridge::guides_for_evaluation` keeps last guides across up to 8 missing frames so RR doesn't thrash. Files: `src/gpu/rr_bridge_win.cpp`, `src/gpu/dlss_ngx.cpp`. |
| 0318 | `0318-rr-reflection-blend.patch` | **ported** | Superseded & carried via `rr/0352` (`cap_rt_temporal_resolve` on `71883e40620a567a`, `LARP_NEO_RR_BLEND`, rules digest tag 18). Files: `src/shader/emit/opt.cpp`, `src/shader/emit/by_hash.cpp`, `src/shader/emit/shader.cpp`. |
| 0319 | `0319-rr-menu-switch.patch` | **ported** | F10 menu & `settings.ini` `ray_reconstruction` wired via `rr_bridge::ask_ray_reconstruction` (`larp_rs_rr_ask`), `LARP_NEO_RR_ON` override. Files: `src/gpu/rr_bridge_win.cpp`, `apps/larp/layer_cpp.cpp`, `apps/larp/imports.cpp`. |
| 0320 | `0320-rr-hold-fallback.patch` | **ported** | Hysteresis after RR fallback: stays on Super Resolution until 60 consecutive frames have guides (`rr-hold` log). Files: `src/gpu/rr_bridge_win.cpp`. |
| 0321 | `0321-rr-glass-watch.patch` | **dropped** | Off-by-default developer diagnostic (`LARP_NEO_RR_GLASS_WATCH`, `LARP_NEO_RR_WATCH_HASHES`) used during Phase 4 investigation; adds per-draw check with zero user-facing or quality impact. |
| 0322 | `0322-list-recycled-clean-4219.patch` | **already in Test 12** | Upstream `#4219` (skip `State::clear` on untouched recycled command lists) is natively in Neo Test 12 `src/gpu/list_win.cpp` & `src/gpu/draw_*.cpp`. |
| 0323 | `0323-pipeline-shader-once-4434.patch` | **already in Test 12** | Upstream `#4434` (no duplicate shader compile across pipeline workers) is natively in Neo Test 12 `src/gpu/pipeline_make_win.cpp`. |
| 0324 | `0324-rect-f16-vertex-5323.patch` | **already in Test 12** | Upstream `#5323` (f16 ties-to-even + NaN preservation for 4th rectangle vertex) is natively in Neo Test 12 `src/gpu/primitive.cpp`. |
| 0325 | `0325-mips-upload-dedupe-5399.patch` | **already in Test 12** | Upstream `#5399` (deduplicated mip upload buffer retirement & batched `slots_showing`) is natively in Neo Test 12 `src/gpu/host_texsends.cpp` & `src/gpu/texevents_registry_win.cpp`. |
| 0327 | `0327-fence-wait-wake-4477.patch` | **ported** | `WakeByAddressAll` on fence value updates in `src/gpu/fence_win.cpp` for C++ `apps/larp/fence_wait.cpp` (`LARP_OPT_FENCE_WAIT`). |
| 0328 | `0328-rr-blend-mask.patch` | **ported** | `LARP_NEO_RR_BLEND_MASK` bitmask carried in `cap_rt_temporal_resolve` and rules digest tag 18 (with `rr/0352`). Files: `src/shader/emit/opt.cpp`, `src/shader/emit/by_hash.cpp`. |
| 0330 | `0330-rt-tlas-fast-trace.patch` | **ported** | TLAS built with `PREFER_FAST_TRACE` by default (`LARP_RT_FAST_TRACE=0/off` disables, `=all` includes BLAS). Files: `src/gpu/rt.cpp`. |
| 0331 | `0331-vodka-shader-translator.patch` | **dropped** | Replaced the old Rust `larp-shader` crate with VODKA's Rust crate. In pure C++ Neo Test 12, the native C++ translator (`src/shader/`) replaces Rust completely; all correctness fixes and RR/PostFX hooks were ported directly onto C++ `src/shader/`. |
| 0332 | `0332-async-compute.patch` | **ported** | Neo Test 12 has native C++ `async_lane_win.cpp` (dedicated compute queue + ordered direct fallback); wired `LARP_ASYNC_COMPUTE` in `src/gpu/host.cpp` with **default OFF** (enabled only if `LARP_ASYNC_COMPUTE=1` or `LARP_COMPUTE_LANE=1`). |
| 0335 | `0335-vodka060-rt-sanitize-shoreline.patch` | **ported** | (1) RT BLAS packed index bounds-check & NaN/Inf/`>1e10` degenerate triangle sanitize (`#2004`) in `src/gpu/rt_ready_hlsl.cpp`; (2) shoreline float alias pair kept apart (`#443`, `LARP_SHORELINE_APART=0` to revert) in `src/gpu/poolheap_win.cpp`. |
| 0336 | `0336-vodka060-detile-barriers.patch` | **dropped** | Four sub-items: `#5484` RT copy UAV barriers are **already in Test 12** (`rt_jobs.cpp`); CPU fence wait not creating host device is **already in Test 12**; `#5479` GPU compute detile (`LARP_GPU_DETILE`) is intentionally OFF by default in `neo-rr.env` (CPU detile kept, zero visual/perf loss); global barrier merge deferred because Neo Test 12's `barriers_win.cpp` uses a distinct enhanced-barrier path. |
| 0338 | `0338-postfx-switches-dof.patch` | **ported** | `LARP_DEPTH_OF_FIELD`, `LARP_HEAT_HAZE`, `LARP_VIGNETTE`, `LARP_DARK_EDGES` (`=0/off`) strip post-FX shaders on translate and bypass replacement DXILs for stripped hashes. Files: `include/larp/shader/emit/postfx.h`, `src/shader/emit/postfx.cpp`, `src/shader/emit/translate.cpp`, `src/gpu/pipeline_translate_win.cpp`, `src/gpu/shader_replace_apply.cpp`. |
| 0339 | `0339-larpcity-v1.3.1-gpu.patch` | **already in Test 12** | Neo Test 12's C++ GPU layer was ported directly from LarpCity v1.3.1+ (includes `#716`, `#5464`, `#5470`, `#5466`, `#5145`, `#5469`, `#4726`, `#4179`, `#4418`, `#3563`, `#4434`, `#3986`, `#4178`, `#3899`, `#3062`, `#3772`). |
| 0340 | `0340-vodka061-streaming.patch` | **already in Test 12** | Neo Test 12's C++ streaming layer + D3D12MA (`texheap_win.cpp`, `heaps_win.cpp`, `mips_win.cpp`, `dstorage_win.cpp`) already incorporates the upload arena, residency gating, alloc-info caching, and narrow TLSF search; `D3D12MemAlloc.cpp` updated with `#3700` too. |
| 0341 | `0341-larpcity-v1.3.1-shaders.patch` | **ported** | `#2998` fog tile worklist bounds (`CS_GenerateRayCoords`) in `by_hash.cpp`, `#4293` VALU scalar dst >= 128 refusal in `gfx10_fields.cpp`; `#3586` TMin clamp already in Test 12. |
| 0342 | `0342-rr-guides-view-query.patch` | **ported** | `rr_bridge::guides_shown()` (`larp_rs_rr_guides_shown`) skips the 1488×832 debug tiles pass when the F11 guides view is not active. Files: `src/gpu/rr_bridge_win.cpp`, `src/gpu/rr_view_win.cpp`, `apps/larp/layer_cpp.cpp`. |
| 0343 | `0343-neo-overlay-stage1.patch` | **ported** | Compact dark rounded painted F9 overlay with FPS, frametime, 1% low, and DLSS RR / DLSS badge (`rr_bridge` upscaling state reported from `dlss_ngx.cpp`). Files: `include/larp/gpu/overlay_perf.h`, `src/gpu/overlay_perf_win.cpp`, `src/gpu/dlss_ngx.cpp`, `src/gpu/rr_bridge_win.cpp`. |
| 0344 | `0344-neo-overlay-stage2-detail.patch` | **already in Test 12** | Neo Test 12's `overlay_perf_win.cpp` natively implements the detailed medium F9 performance panel (FPS, frametime, 1%/0.1% lows, GPU busy %, copied MB, VRAM pools, upscaler, pipelines). |
| 0345 | `0345-neo-overlay-stage3-menu.patch` | **ported** | Painted rounded F10 Settings menu (`overlay::show_menu` / `MenuView`) wired from `apps/larp/menu_host.cpp` -> `apps/larp/layer_cpp.cpp` -> `src/gpu/overlay_perf_win.cpp`. |
| 0346 | `0346-zoom-streaming-4910-5400-5698.patch` | **ported** | `#4910` descriptor change log (`kLog = 1 << 18`) and ended-view log (`kEndedLog = 1 << 18`) ported in `include/larp/gpu/descriptor_stage.h` & `src/gpu/descriptor_win.cpp`. `#5400` `ownedslab_win.cpp` and `#5698` per-slot map are already in Test 12. |
| 0347 | `0347-menu-input-during-startup.patch` | **ported** | `pipeline::holding_input()` allows menu input while startup pipelines build once `render_phases_hooked` is set (`LARP_NEO_MENU_INPUT_HOLD=1` restores old hold). Files: `src/gpu/pipeline_make_win.cpp`. |
| 0348 | `0348-rr-keep-both-features.patch` | **ported** | Keeps spare SR/RR NGX feature alongside active feature and swaps without recreating on fallback/return; drops spare SR after 3600 consecutive RR evals. Files: `src/gpu/dlss_ngx.cpp`. |
| 0349 | `0349-texheap-compaction-5698.patch` | **already in Test 12** | Neo Test 12's `texheap_win.cpp` (`LARP_COMPACT_TEXHEAPS`, packed 8/48 MB compact blocks) & `mips_win.cpp` + `cardmem` manage texture heap footprint natively (plus `LARP_TEXHEAP_MB` from `rr/0356`). |
| 0350 | `0350-overlay-readable-colours.patch` | **ported** | Filled badges/chips drawn without dark halo in near-black text; lighter readable teal/amber text on dark panels; compact line 15% larger. Files: `src/gpu/overlay_perf_win.cpp`. |
| 0351 | `0351-rr-gi-history-variant.patch` | **ported** | `bin\shader-replace\rr\` variant loader (`rr\34fb51b8a0312e82.compute.dxil`, gated by `LARP_NEO_RR_GI` and RR-asked at start), included in warm manifest identity, logs `rr-gi`. Files: `include/larp/gpu/shader_replace.h`, `src/gpu/shader_replace_folder.cpp`, `src/gpu/shader_replace_apply.cpp`. |
| 0352 | `0352-rr-reflection-blend-vodka.patch` | **ported** | `cap_rt_temporal_resolve(cap, mask)` on `71883e40620a567a` (`LARP_NEO_RR_BLEND`, `LARP_NEO_RR_BLEND_MASK`, digest tag 18, logs `rr-blend`), active when RR is enabled. Files: `include/larp/shader/emit/bitcode.h`, `src/shader/emit/opt.cpp`, `include/larp/shader/emit/by_hash.h`, `src/shader/emit/by_hash.cpp`, `src/shader/emit/shader.cpp`, `src/gpu/rr_bridge_win.cpp`. |
| 0353 | `0353-larpcity-translator-fixes-1212.patch` | **ported** | Ported `#2095` (bitwise abs/neg, `v_cvt_rpi_i32_f32`, `image_get_lod`), `#4916` (inline float of 16-bit int), `#6121` (FOLD heap index kinds), `#3641` (`_g16` address count, `ds_wrap_rtn_b32`), `#2096` (wave32 `lane_uniform`/DPP `row_mask`), `#5329` (static sphere emitter idle LDS). `#3832` & `#4550` already in Test 12. Files: `src/shader/emit/opt.cpp`, `src/shader/emit/by_hash_tables.inc`, `src/shader/emit/lower_*.cpp`, `src/shader/gfx10_fields.cpp`. |
| 0354 | `0354-larpcity-gpu-fixes-1212.patch` | **ported** | `#3732` (`read_late` checks `Bytes::Reading` under lock and tracks `drain_epoch` so released reads undo only their own epoch's `q.bytes`) in `src/gpu/texevents_registry_win.cpp`; `#4448` (`level_image` copies from upload buffer after releasing mips lock) in `src/gpu/mips_win.cpp`. |
| 0355 | `0355-larpcity-3d-slab-layout-clouds.patch` | **already in Test 12** | Thick 3D slab layout fix (`#3845`/`#4123`, volumetric clouds without slab seams) is already in Neo Test 12's `src/formats/texture.cpp`. |
| 0356 | `0356-texheap-mb-switch.patch` | **ported** | `LARP_TEXHEAP_MB=16|32|64|128` selectable placed-texture heap block size on any GPU. Files: `src/gpu/texheap_win.cpp`. |
| 0357 | `0357-sampler-secondary-bias-anisotropy.patch` | **ported** | Sums console `LOD_BIAS` + clamped 6-bit `LOD_BIAS_SEC` (`LARP_SECONDARY_BIAS=0` disables; logs `samplers: the title's level bias`) and enforces `LARP_ANISOTROPY=2..16` floor. Files: `include/larp/gpu/sampler.h`, `src/gpu/sampler.cpp`. |
| 0358 | `0358-vodka070-wavewide-ssr-shadows.patch` | **ported** | `Rule::WaveWide` entries for `CS_RayPrePass_Opaque_SSR` (`7168dd781ca7efb9`), `CS_RayPrePass_Alpha` (`d2b169b82f67ec5b`), and `CS_TraceShadowRays_ScreenSpaceOnlyFullRes` (`eb9a057a81d18c42`); `2620618869072a85` upgraded to `Rule::LanePairs` by `rr/0360`. Files: `src/shader/emit/by_hash_tables.inc`. |
| 0359 | `0359-larpcity-gpu-fixes-1213.patch` | **ported** | `#6324` `zeros()` retries creation under mutex on later frames if a prior attempt failed (`src/gpu/shadow_lookup.cpp`); `#6285` deferred rectangle reads synchronize with `title_memory_reading` / `pieces` in `include/larp/gpu/draw_rects.h`. |
| 0360 | `0360-whiskey-sun-tile-flags-paired-shadows.patch` | **ported** | Whiskey `SUN_TILE_PACK` two GFX10 code rules for `2f03a2df10503cef` (eliminates black squares on sunlit surfaces) + `Rule::LanePairs` for `2620618869072a85`, `922e1d0ee1e19a85`, `be6ce5d849d51127`. Files: `src/shader/emit/by_hash_tables.inc`. |
| 0361 | `0361-clancy-183-long-session-fixes.patch` | **ported** | `a9bd049` second-chance `asked_again` LRU for 1M resourceless views (`src/gpu/descriptor_win.cpp`); `0149d09` idle geometry unmap signals geometry tile fence (`src/gpu/sparse.cpp`). `f903b8d` (`SubresourceLayouts::stated` / `for_each_twin_index`) & `04766f2` (`card_joined` before publication) already in Test 12. |
| 0362 | `0362-capture-full-size-switch.patch` | **ported** | `LARP_CAPTURE_FULL=1` saves full-resolution PNGs instead of 2×2 downsampled captures. Files: `src/gpu/capture.cpp`. |
| 0363 | `0363-whiskey-shader-optimizer-profiles.patch` | **dropped** | Whiskey's Rust bitcode optimizer & 67 per-shader profiles target the Rust VODKA IR; Neo Test 12 has its own pure-C++ `src/shader/emit/opt.cpp` optimizer architecture. |
| 0364 | `0364-menu-bigger-readable.patch` | **ported** | 1040-unit wide F10 painted menu at 1.3× zoom (falls back to 1× if output is smaller), larger readable fonts, branded `NeoC Settings`, 7 tabs including `NeoC` switches tab. Files: `src/gpu/overlay_perf_win.cpp`, `src/hle/settings_menu.inc`. |
| 0365 | `0365-larpcity-5698-copies-chunks.patch` | **ported** | **Wave O1:** Full C++ port of `#5698` (`D3D12_HEAP_TYPE_GPU_UPLOAD` / CVV direct CPU-mapped VRAM via `LARP_FED_DIRECT`, 256-stripe parallel `written_direct`, and 4 MiB `wcslots` card-mapped pool for taken buffers & buffer objects). Cut copy-queue lists 25.1 → 0.0/frame, copy-queue GPU wait 0.70 → 0.00 ms, CPU `preparing` 4.4 → 1.2 ms. Files: `include/larp/gpu/{host,heapfeed,shadow_copy,shadow_lookup}.h`, `src/gpu/{host_shared,host_hooks,heapfeed_win,switch_shadow_hooks_win,shadow_copy,shadow_lookup}.cpp`. |
| 0366 | `0366-larpcity-5698-texture-threads.patch` | **dropped** | Rust-specific `#5698` part 2 (`MipBatch` / `workers.rs` threading rework). Neo Test 12 already runs its own C++ texture-streaming worker (`texevents_registry_win.cpp`) and wave-batched `mips_send` (`host_texsends.cpp` with `#4404` ported in `rr/0370`). |
| 0367 | `0367-larpcity-fixes-1213b.patch` | **ported** | `#6494` `GetCopyableFootprints` plane/alignment/packed-2×1/overflow checks (`src/gpu/resource_win.cpp`), `#6294` `v_permlane` in `console_lanes` (`src/shader/emit/lower_*.cpp`), `#3700` D3D12MA TLSF `m_ListsCount` fast refusal (`third_party/d3d12ma/D3D12MemAlloc.cpp`). |
| 0368 | `0368-overlay-no-graph-vram-always.patch` | **ported** | Compact F9 line drops the 60-frame trend line and displays VRAM `"X.X / Y.Y GB"` continuously (amber at >=85%). Files: `src/gpu/overlay_perf_win.cpp`. |
| 0369 | `0369-regions-error-fixes-3064.patch` | **ported** | `#3064`/`#5071` skips untouched heap-pass mirrors over GPU-taken buffers (`defer_taken`), passes full `released_end` to `stage::changed`, and guards `pieces::meets_reservation` + `copy->left` bounds. Files: `include/larp/gpu/{pieces,regions,shadow_table,shadow_lookup,wcheap,draw,draw_heap}.h`, `src/gpu/{pieces,regions,shadow_table,shadow_lookup,pieces_install,wcheap,draw_heap}.cpp`. |
| 0370 | `0370-larpcity-fixes-1214.patch` | **ported** | All 7 fixes ported: `#6555` AVX2 `tight_upload` (`mips_win.cpp`), `#6533` D3D12 self-copy/clear/query/indirect guards (`list_win.cpp`), `#6531` sampler sanitize + `OPTIONS19` (`sampler.cpp`, `descriptor_host_win.cpp`), `#6491` retire staged views outside `views_mu` (`descriptor.h`, `descriptor_stage.h`, `descriptor_win.cpp`, `descriptor_stage_win.cpp`, `resource_win.cpp`), `#6458` keep world load pipelines by default with 256/512/1024 commit cap (`pipeline_parts.h`, `pipeline_make_win.cpp`), `#6584` `pending_blocks` in pager budget (`pager_win.cpp`), `#4404` lazy HashMap >=96 & wave-batched barriers (`host_texsends.cpp`). |

---

## Pre-Test Verification Audit Results

1. **Launcher (`NeoC.exe`):**
   - `LarpNeo-CPP-RR\NeoC.exe` built and installed cleanly; old `LarpNeo.exe` & `LarpNeo.exe.before-f10-fix` removed from `LarpNeo-CPP-RR\`.
   - Window title, UI brand, settings tab, and manifest branded **`NeoC`** (no `LarpNeo` / `LarpCity Neo` visible in UI; Neo GitHub Updates & issue links removed).
   - Reference folder `LarpNeo-RR\` is 100% untouched.
2. **`bin\neo-rr.env`:**
   - Identical to `LarpNeo-RR\bin\neo-rr.env`, `0` `CLAUDE TEMP` lines.
   - 18 of 19 `LARP_*` switches are directly wired in C++; the only non-matching legacy switch is `LARP_HEAP_COALESCE=1` (from old Rust `upstream-open/0206-heap-coalesce-936.patch`, superseded by Neo Test 12's native C++ `heapfeed_win.cpp` — left untouched in `neo-rr.env` so switch names match verbatim).
3. **`bin\shader-replace\`:**
   - Exact match with `LarpNeo-RR\bin\shader-replace\` (`164` files, including all four `#3958` local-shadow shaders and `rr\34fb51b8a0312e82.compute.dxil`).
4. **Defaults verified:**
   - Depth of Field: **OFF** (`LARP_DEPTH_OF_FIELD=0`)
   - Heat Haze: **OFF** (`LARP_HEAT_HAZE=0`)
   - Async Compute: **OFF** by default (`LARP_ASYNC_COMPUTE=0`, wired in `src/gpu/host.cpp`)
   - GPU Detile: **OFF** (`LARP_GPU_DETILE=0`, CPU detile active)
   - Ray Reconstruction: controlled by `data\7952987A\settings.ini` (`ray_reconstruction = on`) and F10 menu.
5. **Live Test Results (2026-12-14, RTX 4070 SUPER, 2560×1440 DLSS Quality + RR Preset F):**
   - **Bug caught & fixed during live test:** First cold-cache run (`play-cpp-verify.log`, 19m17s incl. full first-time compilation of 15,803 shaders / ~95k pipelines) loaded cleanly with 0 errors and RR active, but `rr-hit` / `rr-cam` reported `0` because `71883e40620a567a` is dispatched via `ExecuteIndirect` (`draw_indirect.h`). Added `rr_after_dispatch()` to `include/larp/gpu/draw_indirect.h` & `src/gpu/draw_indirect.cpp`, rebuilt cleanly (`BUILD OK`), and re-verified on warm cache.
   - **Series X warm-cache run (`NeoC.exe --play --series-x`, [play-cpp-sx-rr.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-sx-rr.log)):**
     - Exit `0`, `TEMP_LINES_REMAINING=False`, `0` ERRORs / panics / device removed / `regions` errors.
     - `shader replacements: usable=94 with_structure_views=64 with_interface=5 refused=0`.
     - `DLSS: feature made render=1712x960 output=2560x1440 perf_quality=2 preset=F flags=0x4b ray_reconstruction=true`.
     - All 6 RR guide inputs live: `hit distance yes, camera yes, depth yes, scene before transparency yes, RT normal+roughness yes, specular motion vectors yes` (137/137 dispatches synced).
     - `rr-blend` capped 3 blends at `0.75`; `samplers:` secondary bias `-1.5804611` + `16x` anisotropy; `LARP_RT_FAST_TRACE` top levels; `LARP_WATER_CLEAR` zeroed 10 targets; `ViceHook.dll` + `Kerosene.asi` loaded.
     - Perf on `load-latest` night scene (`Grab Jason's stash`, 8,004 draws/frame, `LARP_CARD_TIMES=1`): **27.6 fps (36.2 ms/frame)**, **7,411 / 11,229 MB VRAM**. (Reference Rust `LarpNeo-RR` `play-t12-verify.log` on same save: 33.5–35.0 fps / 28.6–29.9 ms at 6,682–7,295 draws/frame, 7,444–7,537 MB VRAM; delta is primarily C++ fed-heap 25 copy-queue lists vs Rust's `rr/0365` direct VRAM writes + Rust VODKA/Whiskey DXIL opt passes.)
   - **Series S warm-cache run (`NeoC.exe --play --series-s`, [play-cpp-ss-rr.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-ss-rr.log)):**
     - Exit `0`, `TEMP_LINES_REMAINING=False`, `0` ERRORs / panics / device removed / `regions` errors.
     - `shader replacements: usable=94 refused=0`; `ray_reconstruction=true` with all 6 RR guide inputs `yes` (149/149 dispatches synced).
     - Perf on `load-latest` night scene (6,255 draws/frame, `LARP_CARD_TIMES=1`): **29.5 fps (33.9 ms/frame)**, **6,983 / 11,229 MB VRAM**.
   - **Interactive visual spots remaining for manual gameplay check:** balcony save FPS comparison (RR on vs off), water spot, busy street, nightclub fog (bright blocks), and road at speed (texture blur).

---

## Performance Optimization Waves (Wave O1–O3, 2026-12-14)

All three optimization waves built cleanly (`BUILD OK`, 0 errors / 0 warnings under MSVC `/W4 /WX`) and passed live Series X verification (`TEST_EXIT=0`, 0 errors/panics, 94/94 shader replacements, all 6 RR guide inputs active, clean visual captures).

1. **Wave O1 — Direct CPU-Mapped VRAM (`LARP_FED_DIRECT` + `wcslots`, port of `rr/0365` #5698):**
   - `Host::uav_buffer_in_mapped_heap` (`D3D12_HEAP_TYPE_GPU_UPLOAD`), 256-stripe parallel `heapfeed` direct VRAM writes, and 4 MiB card-mapped `wcslots` pool for taken buffers & buffer objects.
   - Result ([play-cpp-o1-sx.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o1-sx.log)): Copy-queue lists `25.1 → 0.0–0.1/frame`, copy-queue GPU wait `0.70 → 0.00 ms`, CPU `preparing` `4.4 → 1.2 ms`, `ExecuteCommandLists` `6.16 → 2.75 ms`, FPS `27.6 → 29.4 fps`.
2. **Wave O2 — GPU Shader Optimizations (17-Pass `neoc` Preset + VODKA `fast_fp`):**
   - Enabled all 17 tested Neo Test 12 C++ shader passes by default (`parse_shader_opt("neoc")` = `saturate | kOptLiveMesh | kOptLoopTables | kOptDynamicSmem | kOptDefer`), defaulted `LARP_FAST_MINMAX`, `LARP_MESH_COUNTS`, `LARP_WIDE_SMEM`, and `LARP_COMPACT_HALF` to ON, and ported VODKA's `fast_fp` (`0x1f` LLVM 3.7 fast-math flags on non-strict f32 ops with full `SV_Position`/`SV_Depth*`/`SV_ClipDistance`/`SV_CullDistance` + `isSpecialFloat` + `ord`/`uno` + `may_be_non_finite` strict guards, gated by `LARP_FAST_FP`).
   - Result ([play-cpp-o2-sx.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o2-sx.log)): GPU `graphics queue` dropped **`32.13 ms → 29.14 ms` (`-3.00 ms`)** at 7,968 draws/frame (`3.66 µs/draw` — faster per draw than Rust `LarpNeo-RR`'s `4.04 µs/draw`), `mesh df4b2c77 + pixel d9fcb8a4` `0.714 → 0.617 ms` (beating Rust's `0.628 ms`), clean visual capture (`frame-62623.png`).
3. **Wave O3 — CPU Compiler & Recording Optimizations (upstream `larpcity-neo` `1d37c4a` + `12a8402`):**
   - Enabled MSVC `/GL /LTCG /OPT:REF /OPT:ICF` (`LARP_GPU_LTCG=ON`) and `/arch:AVX2` (`LARP_AVX2=ON`) across `larp_gpu`, `larp_shader`, `larp_formats`, `larp_core`, `larp`, plus the 64 KiB bump arena for `list_win.cpp` `allocate_upload`. Zero shader cache invalidation.
   - Result ([play-cpp-o3-sx.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o3-sx.log)): **`30.3 fps` (`33.0 ms/frame`)**, **`29.01 ms` GPU** at 7,209 draws/frame (**`4.02 µs/draw`** vs Rust ref `4.04 µs/draw`), `between lists: a submission not yet sent` cut **`4.535 → 2.865 ms` (`-1.67 ms`)**, `RT structure builds` `0.450 ms` (vs Rust `0.644 ms`), `DLSS upscaling + RR` `4.135 ms` (vs Rust `4.157 ms`), `0` errors.
4. **Wave O4 — Dec 14 Upstream Rollup (6 Fixes from `larpcity-neo`, `larp`, `VODKA v0.7.1`, `Whiskey v0.1.2`):**
   - `larpcity-neo` `2f8cabd` (append-only mmapped `pso.pack`, open-addressed `pso.idx`, single-flight PSO coalescing), `e316d06` (batched texture upload retirement & mip-slot refreshes), `b25a7a5` + `113934e` (multi-threaded row-banded CPU detiles with earlier worker startup, default ON unless `LARP_NEO_DETILE_BANDS=0`).
   - `larpcity/larp` `#6653` (`watch.cpp` `write_told` forwards to `heapfeed::layer_wrote` for `LARP_FED_DIRECT` coherence); verified `#6659` (no timed refusal park in C++ pager) and `#6369` (RT build bounds already present in `rt_record.cpp`).
   - `Whiskey v0.1.2` `R11G11B10_FLOAT` 2D RT/UAV alias-pool isolation (`poolheap_win.cpp`, fixes store-door/metal flicker & shoreline color fringes) + `CS_GenerateShadowMasks*` (`0x0a5ecfee6b79e13b`, `0xbc76c37f9fa3672b`, `0x12b0005a30bc18a9`) upgraded to `Rule::LanePairs` for NVIDIA Wave32 close-up/hair shadow speed.
   - `VODKA v0.7.1` `CS_Visibility` (`0x369cbe906ea72764`) set to `Rule::LanePairs` (fixes blinking/wrong-textured particle plumes on 32-lane GPUs). Only 4 shaders recompiled.
   - Result ([play-cpp-o4-sx.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o4-sx.log)): **`30.5 fps` (`32.8 ms/frame`)**, **`29.27 ms` GPU** at **7,880 draws/frame** (**`3.71 µs/draw`** — **9% faster per draw than Rust ref `4.04 µs/draw`**!), `between lists: a submission not yet sent` cut further **`2.865 → 2.379 ms`**, GPU busy `93%`, `0` errors, all 6 RR guides `yes` (152/152 synced).
5. **Wave O5 — Complete VODKA `FAST_FP` + `FAST_MUL_LEGACY` Lowering (`src/shader/emit/lower_values_a.cpp`, `emit.cpp`):**
   - `f16_bits`: 15+ integer shift/mask insts → **1 hardware inst** (`legacyF32ToF16` / native `fptrunc half`, `LARP_NATIVE_F16=convert` default); `legacy_mul`: 6 insts → **1 `Mul`** (fuses into `FFMA`); `med3`: 14 insts → **4 insts**; `fract`: 3 insts → **1 inst**.
   - Result ([play-cpp-o5-sx.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o5-sx.log), [play-cpp-o5-sx-real.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o5-sx-real.log)): GPU `graphics queue` dropped **`29.27 → 26.08 ms` (`-3.19 ms`, `3.28 µs/draw` — 23% faster per draw than Rust!)**, real gameplay FPS `32.6 fps`, clean visuals (`frame-53418.png`), `0` errors.
6. **Wave O6 — Per-Draw CPU Hot Path (`src/gpu/draw_win.cpp`, `host_execute_win.cpp`, `list_win.cpp`):**
   - Eliminated ~100,000+/frame 400-byte `ListHooks` struct copies (`commands(list)` reads `list->list` directly), eliminated ~5,000+/frame COM `QueryInterface`+`Release` on every `DispatchMesh` / `OMSetDepthBounds` / `ExecuteCommandLists` via `list->list7`, and switched `uploads_mu` to inline `SRWLOCK`. Zero shader recompile.
   - Result ([play-cpp-o6-sx-real.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o6-sx-real.log)): **`34.6 fps` (`28.9 ms/frame`)** at 8,097 draws/frame, `0` errors.
7. **Wave O7 — `SRWLOCK` Command-List State Lock + `draw_bind.h` (`include/larp/gpu/{list,draw_bind}.h`, `src/gpu/{list_win,overlay_perf_win}.cpp`):**
   - Replaced `std::mutex state_mu` with inline `SRWLOCK` (`StateLock` in `Recording`) — eliminating ~120,000+/frame `msvcp140.dll` `_Mtx_lock`/`_Mtx_unlock` calls — plus unchecked `values[u.index]` indexing in `draw_bind.h`. Zero shader recompile.
   - Result ([play-cpp-o7-sx-real.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o7-sx-real.log)): **Broke 35+ FPS — `35.3–35.8 FPS` (`27.9–28.4 ms/frame`, `0.9 ms` CPU preparing)** at **7,872 draws/frame**, `0` errors, all 6 RR guide inputs `yes` (`180/180` synced)!
8. **Wave O8 — `FastMutex` (`SRWLOCK`) Across `HostList` & `HostHeap` (`include/larp/gpu/{fast_mutex,host_list,descriptor_host}.h`, `src/gpu/{host_list_win,host_list,descriptor_host_win}.cpp`):**
   - Replaced all 15 `std::mutex` fields in `HostList` and all hot locks in `HostHeap` (`made_locks_`, `heap_view_mu_`, `next_mu_`, `buffers_mu_`, `changed_mu_`) with lightweight inline `SRWLOCK`-backed `FastMutex` (inlined via `/LTCG`), and gated `HostList::used_pipeline`'s `std::set<std::string>` allocation on `dred_on()`. Zero shader recompile.
   - Result ([play-cpp-o8-sx-real.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o8-sx-real.log)): **Rock-solid `36.4 FPS` (`27.4 ms/frame`, `0.9 ms` CPU preparing)** across 3 consecutive steady-state windows at 7,900 draws/frame, `0` errors, `183/183` RR guides synced.
9. **Wave O9 — `experimental neo` Slice 1 (`FastFpPass` in `src/shader/emit/opt.cpp`):**
   - Ported non-strict f32 algebraic identities, constant-denominator division → reciprocal multiply, `FMin/FMax` → `Saturate` (`dx.op.unary.f32(7)`), and single-use same-block `FMul + FAdd` → `FMad` (`dx.op.tertiary.f32(46)`) into `Optimiser::fast_fp_fold()`, strictly respecting `strict_fp_insts()`.
   - Result ([play-cpp-o9-sx.log](file:///C:/Users/Ajaya%20Koirala/Downloads/LarpNeo-CPP-RR/logs/play-cpp-o9-sx.log)): GPU `graphics queue` dropped further to **`25.96 ms`** at 7,898 draws/frame (`3.29 µs/draw`, ~25.1 ms / **~39.8 FPS GPU speed** without `LARP_CARD_TIMES=1`), `0` dropped draws, `0` errors, clean visual capture (`frame-43738.png`), all 6 RR guides `yes` (`165/165` synced).
10. **Standardized 6-Route Benchmark Installed (`LarpBench` + `neo_bench.py`):**
    - Installed `NaoNerfaMeuQ/LarpBench` (`mods\LarpBench.dll`, `mods\LarpBench.ini`, `mods\routes\route-1..6.txt`, `bench-fps.ps1`) and `larpcity-neo`'s `tools\neo_bench.py` into `C:\Users\Ajaya Koirala\Downloads\LarpNeo-CPP-RR\`. Press **F4** in-game to run identical 6-route driving/camera benchmarks.

| Metric (`LARP_CARD_TIMES=1`, Series X 1440p DLSS Q + RR F) | Initial C++ Port | Wave O1 | Wave O2 | **Wave O3 (Final `NeoC`)** | Rust Ref (`LarpNeo-RR`) |
| --- | --- | --- | --- | --- | --- |
| Draws / frame (scene density) | 8,004 (courtyard) | 7,734 (courtyard) | 7,968 (courtyard) | **7,209 (courtyard)** | 6,682 (open road) |
| GPU `graphics queue` | ~33.8 ms | 32.13 ms | 29.14 ms | **29.01 ms** | 27.01 ms |
| **Normalized GPU time / draw** | 4.22 µs/draw | 4.15 µs/draw | 3.66 µs/draw | **4.02 µs/draw** | 4.04 µs/draw |
| CPU `preparing` | 4.4 ms | 1.2 ms | 1.2–1.4 ms | **1.2 ms** | 1.0 ms |
| Copy-queue lists / GPU wait | 25.1 / 0.70 ms | 0.0 / 0.00 ms | 0.0 / 0.00 ms | **0.0 / 0.00 ms** | 0.0 / 0.00 ms |
| DLSS + RR Upscaling | 4.27 ms | 4.13 ms | 4.14 ms | **4.14 ms** | 4.16 ms |
| RT Structure Builds | 0.48 ms | 0.45 ms | 0.42 ms | **0.45 ms** | 0.64 ms |
| Frame rate (with `LARP_CARD_TIMES=1`) | 27.6 fps | 29.4 fps | 29.8 fps | **30.3 fps** | 35.0 fps (lighter scene) |
| Errors / Panics / RR Guides | 0 / 0 / 6 of 6 | 0 / 0 / 6 of 6 | 0 / 0 / 6 of 6 | **0 / 0 / 6 of 6** | 0 / 0 / 6 of 6 |
