<div align="center">

# NeoC-Continued

**Standalone Pure-C++23 Direct3D 12 Graphics Runtime & Launcher**

*Higher FPS · Sub-8 GB Peak VRAM · Flicker-Free RT Reflections · NVIDIA Reflex 2 Frame Warp*

[![Latest Release](https://img.shields.io/github/v/release/ajayakrl97-ship-it/NeoC-Continued?style=for-the-badge&color=2ea44f)](https://github.com/ajayakrl97-ship-it/NeoC-Continued/releases/latest)
![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6?style=for-the-badge&logo=windows)
![Language](https://img.shields.io/badge/Runtime-Pure%20C%2B%2B23%20%2F%20D3D12-00599C?style=for-the-badge&logo=cplusplus)
![VRAM](https://img.shields.io/badge/Peak%20VRAM-%3C%208.0%20GB-76B900?style=for-the-badge&logo=nvidia)

[Download Latest Release](https://github.com/ajayakrl97-ship-it/NeoC-Continued/releases/latest) · [Benchmark Results](#-benchmark-results) · [Quick Start](#-quick-start) · [Reflex 2 Setup](#-nvidia-reflex-2-frame-warp) · [Changelog](#-optimization-waves-o1o18)

</div>

---

## What Is NeoC-Continued?

**NeoC-Continued** is an actively optimized, pure-C++23 Direct3D 12 runtime (`larp.exe`) and standalone launcher (`NeoC.exe`) built with `-DLARP_CPP_GPU=ON -DLARP_RUST_GPU=OFF` (zero Rust graphics runtime overhead).

It focuses on four concrete goals **without downgrading graphics settings, resolution, or ray tracing**:

1. **Maximum Frame Rate:** Eliminates CPU submission bottlenecks (`0.8–1.0 ms/frame` idle) and optimizes shader codegen across all 655+ game shaders.
2. **Rock-Solid VRAM Safety Net:** Keeps peak VRAM under **8.0 GB** across 17-minute multi-route sessions on 12 GB GPUs — eliminating WDDM memory-spill stutters and freezes.
3. **Clean Ray-Traced Visuals:** Fixes the notorious **building & balcony RT reflection flicker** (`6d7fe7745ab9c6d8`) *without* disabling ray-traced reflections.
4. **Ultra-Low Latency:** Ships with **NVIDIA Reflex Boost** enabled by default and opt-in **NVIDIA Reflex 2 Frame Warp** (`NVSDK_NGX_Feature_Latewarp`, feature 15) with pure-rotation warping.

---

## Benchmark Results

All numbers measured on **RTX 4070 SUPER (12 GB)** · **2560×1440** · **Series X** · **DLSS Quality + Ray Reconstruction** using **LarpBench** (75% route speed, 14:00, weather 3).

### Before vs. After (Route 1)

| Metric | Early Baseline | **NeoC v1.1-O18** | Improvement |
| :--- | :---: | :---: | :---: |
| **Route 1 Average FPS** | 33.2 fps | **36.3 fps** | **+3.1 fps (+9.3%)** |
| **Route 1 Peak 5s FPS** | 39.8 fps | **45.9 fps** | **+6.1 fps** |
| **Peak Game VRAM** | 10,487 MB *(WDDM spill)* | **7,975 MB** | **-2,512 MB** *(3.25 GB headroom)* |
| **CPU Submission Idle** | ~3.1 ms/frame | **0.81–1.02 ms/frame** | **-68% CPU idle** |
| **Building/Balcony RT Flicker** | Flickering | **Fixed** *(RT reflections intact)* | Clean visuals |

### Full 6-Route `LarpBench` Stability Run (17 Minutes, 0 Errors)

| Route | Avg FPS | Min 5s FPS | Avg Frame Time | Avg / Peak VRAM |
| :--- | :---: | :---: | :---: | :---: |
| Route 1 | **35.6 fps** | 30.3 fps | 28.3 ms | 7,427 / 7,774 MB |
| Route 2 | **33.9 fps** | 28.6 fps | 29.6 ms | 7,601 / 7,767 MB |
| Route 3 | **34.3 fps** | 28.7 fps | 29.3 ms | 7,590 / 7,670 MB |
| Route 4 | **33.8 fps** | 30.0 fps | 29.6 ms | 7,678 / 7,700 MB |
| Route 5 | **36.0 fps** | 31.0 fps | 27.9 ms | 7,823 / 7,939 MB |
| Route 6 | **34.8 fps** | 30.3 fps | 28.8 ms | 7,894 / 7,934 MB |
| **6-Route Mean** | **34.7 fps** | **28.6 fps** | **28.9 ms** | **Peak: 7,939 MB** *(budget 11,229 MB)* |

> **Health:** `0` engine errors · `0` dropped draws · `94/94` shader replacements active · all 6 Ray Reconstruction guides active (`184/184`).

---

## Highlights & Engineering Changes

| Area | What Changed | Why It Matters |
| :--- | :--- | :--- |
| **Pure C++23 Runtime** | Compiled with `/GL /LTCG /arch:AVX2`; replaced hot `std::mutex` locks with `SRWLOCK` `FastMutex` across host lists, heaps, staging, shadow lookup, and 256 heapfeed stripes; zero per-draw heap allocations. | Cuts CPU submission idle to ~0.9 ms/frame and eliminates lock contention stalls. |
| **VRAM Safety Net** | Raised alias-pool sharing threshold to 12 GiB (protected by `R11G11B10_FLOAT` alias isolation) and tightened memory budget margin. | Drops VRAM by ~820+ MB and keeps 17-min peak under 8.0 GB, eliminating WDDM spill freezes. |
| **HLE Worker Offload** | Enabled `LARP_AUDIO_DECODE_THREAD`, Pro Audio MMCSS `LARP_SOUND_THREADS`, and `LARP_DSTORAGE_WORKER_HANDLES` by default. | Offloads 99% of audio decode CPU time off the game/render thread. |
| **Shader Compiler** | 17-pass DXIL optimizer, `FAST_FP` + `FAST_MUL_LEGACY`, branchless native DXIL `f16` ALU (`NativeF16Pass`), and `LanePairs` for shadow masks & visibility compute shaders. | Faster GPU execution across all compiled game shaders with zero visual regressions. |
| **Anti-Flicker RT Fix** | Patched all 39 `RayDesc` queries across all 8 RT V-Buffer & gather shaders (`6d7fe774`, `381ef164`, `8e5d070d`, `3592426e`, `aeb93e08`, `36f04a4e`, `3d121c93`, `be1e7049`) with a safe `TMin` self-intersection bias (`min(0.02f, tmax * 0.25f)`). | Eliminates building/balcony reflection flicker on jittered frames **while keeping RT reflections intact** (+0.7 fps bonus). |
| **NVIDIA Reflex 2** | Integrated `NVSDK_NGX_Feature_Latewarp` (NGX feature 15) with NVIDIA-signed `nvngx_latewarp.dll` (`v310.7.0.0`) using pure-rotation camera warping. | Lower camera-turn latency with zero translation parallax cuts around the 3rd-person character. |

---

## Quick Start

1. Download **`NeoC-v1.1-O18-win64.zip`** from [**Releases**](https://github.com/ajayakrl97-ship-it/NeoC-Continued/releases/latest).
2. *(Optional)* Verify the download against `SHA256SUMS.txt`:
   ```powershell
   Get-FileHash .\NeoC-v1.1-O18-win64.zip -Algorithm SHA256
   ```
3. Extract the zip to a clean folder (do **not** overwrite an older install if you want to compare side by side).
4. Launch **`NeoC.exe`**, point it to your game directory, select **Series X** (or **Series S**), and click **Play**.

---

## NVIDIA Reflex 2 Frame Warp

Reflex 2 Frame Warp is **off by default** so baseline FPS is untouched. To enable it, open `bin\neo-rr.env` and add:

```ini
LARP_FRAME_WARP=1
```

Optional tuning (default `1.9`, valid range `0.5` to `4.0` degrees):

```ini
LARP_FRAME_WARP_REACH=1.9
```

- **How to confirm it is active:** Check `logs\play.log` for:
  ```text
  frame warp (Reflex 2): NGX feature 15 created 2560x1440 format=24 reach=1.9 deg
  frame warp (Reflex 2): active and warping frames (2560x1440, depth=1712x960, inverted=1)
  ```
- **Pure-rotation mode:** Warps camera turning only and skips warping when walking straight — preventing disocclusion cuts around the 3rd-person character.
- **Performance cost:** ~0.5–1.0 ms (~1 fps) while actively turning the camera; ~0 fps when walking straight or turned off.

---

## Built-In Benchmarking (`LarpBench`)

`LarpBench.dll` and all 6 benchmark routes are included out of the box:

1. Load a **freeroam save** (not mid-mission).
2. Press **`F4`** in-game to open the LarpBench menu, then press **Enter** to start.
3. Reports are saved to `mods\bench\bench-YYYYMMDD-HHMMSS.txt`.

---

<details>
<summary><b>Optimization Waves (O1–O18) Full Breakdown</b></summary>

- **Waves O1–O5:** Pure-C++23 graphics port (`-DLARP_CPP_GPU=ON -DLARP_RUST_GPU=OFF`), standalone `NeoC.exe` launcher, `/GL /LTCG /arch:AVX2`, direct heap feed (`wcslots`), memory-mapped `pso.pack`, row-banded CPU detiles, `R11G11B10_FLOAT` alias isolation, `CS_GenerateShadowMasks*` & `CS_Visibility` `LanePairs`.
- **Waves O6–O9:** 17-pass shader optimizer preset, `FAST_FP` + `FAST_MUL_LEGACY`, `SRWLOCK` `FastMutex` in `HostList`/`HostHeap`, `FastFpPass` integration.
- **Wave O10:** Eliminated per-draw `std::vector` heap allocations in `draw_tables.h`, reduced persistent-table map lookups from 3 to 1, `const ListHooks&` zero-copy reference returns, skipped per-draw `cardzones_mark` hooks when profiling is off.
- **Waves O11–O12:** `FastMutex::try_lock()`, replaced 11 hot `std::mutex` locks in `descriptor_stage`, 8 in `Shadow`/`Card`/`Lines` (-576 B per `Shadow`), `g_loose_lock`/`g_sends_lock`, and all 256 `heapfeed` stripe locks; ported branchless native DXIL `f16` ALU (`NativeF16Pass`).
- **Wave O13:** 9.5 GB VRAM safety net (`kShareUnder = 12 GiB`, tightened budget target), HLE audio decode + Pro Audio MMCSS + DirectStorage worker threads defaulted on (`-823 MB` VRAM, `+1.3 fps` on Route 1).
- **Wave O14:** Audited external shader/runtime drops (cleanly rejected unstable zero-GS shaders), fixed building/balcony RT flicker in `6d7fe7745ab9c6d8.compute.dxil` (`+0.7 fps`), and integrated pure-rotation NVIDIA Reflex 2 Frame Warp.

- **Wave O15:** Direct zero-round-trip i16 -> half native ALU across all scalar & packed 16 ops (dd/sub/mul/fma/fmac/mad/mac/min/max/max3/min3/med3 + .clamp) and DXIL  x1f fast-math flags on TypeDef::Half (itcode.cpp, lower_valu_c.cpp, cache tag 34).
- **Wave O16:** Static BLAS + TLAS PREFER_FAST_TRACE (LARP_RT_FAST_TRACE=all), LARP_OPT_EARLY_COPY_SIGNAL, LARP_OPT_FEED_CURSOR, and thread-local LARP_COPY_MEMO enabled by default (+1.2 fps 5s lows).
- **Wave O17:** Extended anti-flicker TMin self-intersection bias to all 7 remaining RT V-Buffer & gather shaders (39 total RayDesc sites fixed, peak VRAM down to 7,771 MB).
- **Wave O18:** In-place global barrier coalescing, kFull absorption, and pure read-to-read global barrier elision in arriers_win.cpp (zero heap allocations).

</details>

<details>
<summary><b>Default Switches in <code>bin\neo-rr.env</code></b></summary>

```ini
LARP_HDR=1
LARP_HDR_PAPER_WHITE=180
LARP_HDR_MAX_NITS=400
LARP_DEPTH_OF_FIELD=0
LARP_HEAT_HAZE=0
LARP_REFLEX=boost
LARP_F16_NATIVE=1
LARP_NEO_RT_COUNTS_ON_CARD=1
LARP_HEAP_COALESCE=1
LARP_OPT_RECORD_PRIORITY=1
LARP_NEO_PAGER_PARK=1
LARP_ASYNC_COMPUTE=0
LARP_GPU_DETILE=0
LARP_NEO_RR_BLEND=0.75
LARP_NEO_RR_GI=0
LARP_ANISOTROPY=16
LARP_NEO_TITLE_DENOISERS=on
LARP_NEO_TITLE_SHADOWS=on
LARP_PANEL_CORNER=bottom-right
```

- **Wave O15:** Direct zero-round-trip i16 -> half native ALU across all scalar & packed 16 ops (dd/sub/mul/fma/fmac/mad/mac/min/max/max3/min3/med3 + .clamp) and DXIL  x1f fast-math flags on TypeDef::Half (itcode.cpp, lower_valu_c.cpp, cache tag 34).
- **Wave O16:** Static BLAS + TLAS PREFER_FAST_TRACE (LARP_RT_FAST_TRACE=all), LARP_OPT_EARLY_COPY_SIGNAL, LARP_OPT_FEED_CURSOR, and thread-local LARP_COPY_MEMO enabled by default (+1.2 fps 5s lows).
- **Wave O17:** Extended anti-flicker TMin self-intersection bias to all 7 remaining RT V-Buffer & gather shaders (39 total RayDesc sites fixed, peak VRAM down to 7,771 MB).
- **Wave O18:** In-place global barrier coalescing, kFull absorption, and pure read-to-read global barrier elision in arriers_win.cpp (zero heap allocations).

</details>

---

## Disclaimer

This project distributes only the runtime, launcher, shader replacements, and configuration defaults. **No game files, saves, or copyrighted assets are included.**