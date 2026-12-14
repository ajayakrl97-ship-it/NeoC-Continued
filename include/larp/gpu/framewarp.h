// NVIDIA Reflex 2 Frame Warp ("Latewarp", NGX feature 15) for NeoC.
// Opt-in via LARP_FRAME_WARP=1 (default off). When off, every entry is a fast no-op.
#pragma once

#include "larp/core/base.h"

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace larp::gpu::framewarp {

// True when Reflex 2 Frame Warp is enabled via LARP_FRAME_WARP=1 (cached once).
[[nodiscard]] bool wanted() noexcept;

// Records a Reflex 2 Frame Warp pass on `list`, reading `source` (already in COPY_SOURCE)
// and returning our warped output texture (left in COPY_SOURCE) to copy into the back buffer.
// Returns nullptr if Frame Warp is off, unavailable, or skipped for this frame (caller uses `source`).
[[nodiscard]] ID3D12Resource* record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
                                     u32 width, u32 height, i32 format);

// Releases Frame Warp feature and intermediate textures before a swap-chain resize (GPU idle).
void before_resize() noexcept;

}  // namespace larp::gpu::framewarp
