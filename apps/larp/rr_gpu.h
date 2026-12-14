// The Neo RR project's C++ Ray Reconstruction module: its own small D3D12 compute passes (rr_cpp.h), on the
// host device and recorded into the title's host lists that the Rust layer hands the module's hooks.
//
// A pass has one root signature: `constants` 32-bit root constants at b0, then one descriptor table of
// `srvs` shader views (t0..) and `uavs` unordered views (u0..). Its shader is compiled from HLSL with the
// system's d3dcompiler_47.dll (cs_5_1), loaded at the first pass, so nothing new is linked. Views go into a
// shader-visible heap of the pass's own, used as a ring: the views of a recording last until that list has
// run (rings of 64 recordings; a frame records a pass a few times at most).
//
// A recording sets heaps, root signature and pipeline on the list: the hook that recorded it returns true
// so the Rust layer sets the title's own again (rrbridge.rs).
#pragma once

#if defined(_WIN32)

#include <d3d12.h>

#include <atomic>
#include <cstdint>
#include <span>
#include <string>

namespace larp::app::rr_gpu {

// The typed format a shader's view of a texture of `format` takes (a typeless or depth format's first
// plane); DXGI_FORMAT_UNKNOWN for a typeless format not known here.
DXGI_FORMAT typed(DXGI_FORMAT format);

// A view of a texture's first subresource for a pass: the texture and the format to view it with
// (DXGI_FORMAT_UNKNOWN: typed() of its own). A null texture makes a null view.
struct View {
  ID3D12Resource* texture = nullptr;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

class Pass {
 public:
  // Makes the root signature, the pipeline and the heap; false with why in *why if anything failed.
  bool make(ID3D12Device* device, const std::string& hlsl, uint32_t srvs, uint32_t uavs, uint32_t constants,
            std::string* why);
  [[nodiscard]] bool made() const { return pipeline_ != nullptr; }

  // Records the pass into `list`: its views, its constants (`constants` 32-bit values, as made), a
  // dispatch of groups x groups, and an unordered-access barrier after it.
  void record(ID3D12GraphicsCommandList* list, std::span<const View> srvs, std::span<const View> uavs,
              const void* constants, uint32_t groups_x, uint32_t groups_y);

 private:
  static constexpr uint32_t kRing = 64;
  ID3D12Device* device_ = nullptr;
  ID3D12RootSignature* root_ = nullptr;
  ID3D12PipelineState* pipeline_ = nullptr;
  ID3D12DescriptorHeap* heap_ = nullptr;
  D3D12_CPU_DESCRIPTOR_HANDLE cpu_{};
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_{};
  uint32_t step_ = 0;
  uint32_t srvs_ = 0;
  uint32_t uavs_ = 0;
  uint32_t constants_ = 0;
  std::atomic<uint32_t> next_{0};
};

// A 2D texture of the module's in the default heap, `width` x `height` of `format`, usable as an
// unordered view and kept in the unordered access state; null with why in *why on failure.
ID3D12Resource* make_texture(ID3D12Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format,
                             const wchar_t* name, std::string* why);

}  // namespace larp::app::rr_gpu

#endif  // _WIN32
