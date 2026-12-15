// host.rs's HostList: the real ResourceBarrier of HostListCalls, and host.rs's transition (18184).
#include "larp/gpu/host_list.h"

#include "larp/gpu/host_device.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>

#include <vector>

namespace larp::gpu {

void fast_mutex_lock(void** ptr) noexcept {
  static_assert(sizeof(SRWLOCK) == sizeof(void*));
  AcquireSRWLockExclusive(reinterpret_cast<SRWLOCK*>(ptr));
}

void fast_mutex_unlock(void** ptr) noexcept {
  ReleaseSRWLockExclusive(reinterpret_cast<SRWLOCK*>(ptr));
}

bool fast_mutex_try_lock(void** ptr) noexcept {
  return TryAcquireSRWLockExclusive(reinterpret_cast<SRWLOCK*>(ptr)) != 0;
}

}  // namespace larp::gpu

namespace larp::gpu::host {

D3D12_RESOURCE_BARRIER transition(const Transition& t) noexcept {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
  // A borrowed pointer; the barrier never releases it.
  b.Transition.pResource = t.resource;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(t.before);
  b.Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(t.after);
  return b;
}

void real_resource_barrier(ID3D12GraphicsCommandList* list, std::span<const Transition> barriers) {
  std::vector<D3D12_RESOURCE_BARRIER> made;
  made.reserve(barriers.size());
  for (const Transition& t : barriers) made.push_back(transition(t));
  // An open list and live textures.
  list->ResourceBarrier(static_cast<UINT>(made.size()), made.data());
}

// ---- gpu-host-8b: the list's other commands ----

void real_end_event(ID3D12GraphicsCommandList* list) { list->EndEvent(); }

std::optional<std::string> real_close(ID3D12GraphicsCommandList* list) {
  const HRESULT hr = list->Close();
  if (SUCCEEDED(hr)) return std::nullopt;
  return error_text(error_from_thread(hr));
}

void real_set_marker(ID3D12GraphicsCommandList* list, u32 metadata, const u16* text, u32 bytes) {
  // The runtime copies the text when it records the marker.
  list->SetMarker(metadata, text, bytes);
}

void real_begin_event(ID3D12GraphicsCommandList* list, u32 metadata, const u16* text, u32 bytes) {
  list->BeginEvent(metadata, text, bytes);
}

void real_uav_barrier(ID3D12GraphicsCommandList* list) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
  b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
  list->ResourceBarrier(1, &b);
}

// VODKA v0.7.3 order_uav_inputs: per-resource scoped UAV barriers instead of a full-chip null UAV drain.
void real_uav_barrier_resources(ID3D12GraphicsCommandList* list, std::span<ID3D12Resource* const> resources) {
  if (resources.empty()) return;
  D3D12_RESOURCE_BARRIER stack[16]{};
  std::vector<D3D12_RESOURCE_BARRIER> heap;
  usize count = 0;
  const auto push = [&](ID3D12Resource* res) {
    if (res == nullptr) return;
    if (heap.empty()) {
      for (usize i = 0; i < count; ++i)
        if (stack[i].UAV.pResource == res) return;
      if (count < 16) {
        stack[count].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        stack[count].Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        stack[count].UAV.pResource = res;
        ++count;
        return;
      }
      heap.assign(stack, stack + count);
    }
    for (const auto& b : heap)
      if (b.UAV.pResource == res) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    b.UAV.pResource = res;
    heap.push_back(b);
  };
  for (ID3D12Resource* res : resources) push(res);
  if (!heap.empty()) {
    list->ResourceBarrier(static_cast<UINT>(heap.size()), heap.data());
  } else if (count > 0) {
    list->ResourceBarrier(static_cast<UINT>(count), stack);
  }
}

void real_copy_buffer_region(ID3D12GraphicsCommandList* list, ID3D12Resource* to, u64 to_at, ID3D12Resource* from,
                             u64 from_at, u64 bytes) {
  list->CopyBufferRegion(to, to_at, from, from_at, bytes);
}

void real_release_list(ID3D12GraphicsCommandList* list) { list->Release(); }

}  // namespace larp::gpu::host
