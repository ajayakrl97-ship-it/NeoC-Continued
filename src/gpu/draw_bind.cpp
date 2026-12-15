// draw.rs's State::bind (gpu-draw-8b) with the layer's modules. See
// draw_bind.h.
#include "larp/gpu/draw_bind.h"

#include <format>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

#include "larp/core/log.h"
#include "larp/gpu/descriptor.h"
#include "larp/gpu/descriptor_host.h"
#include "larp/gpu/draw_heap.h"
#include "larp/gpu/draw_ready.h"
#include "larp/gpu/draw_roots.h"
#include "larp/gpu/draw_tables.h"
#include "larp/gpu/heapfeed.h"
#include "larp/gpu/host_list.h"
#include "larp/gpu/list.h"
#include "larp/gpu/pipeline.h"
#include "larp/gpu/shadow_copy.h"
#include "larp/shader/emit/shader.h"

// After shadow_copy.h: d3d12.h's rpcndr.h defines `small`.
#include <d3d12.h>

namespace larp::gpu::draw {

namespace {

constexpr const char* kModule = "larp_gpu::draw";

// The Rust's `once!`: said the first time only, per call site.
void warn_once(std::once_flag& flag, const std::string& text) {
  std::call_once(flag, [&] { log_text(Level::Warn, kModule, text); });
}

void write_promoted_null(const descriptor::host::HostHeap& host, u32 slot, bool uav, u8 encoded_shape) {
  ID3D12Device* const dev = descriptor::host::host_hooks().device ? descriptor::host::host_hooks().device() : nullptr;
  if (dev == nullptr) {
    host.make_null(slot);
    return;
  }
  const u8 base = encoded_shape & 0x3Fu;
  const bool is_uint = (encoded_shape & 0x80u) != 0;
  const DXGI_FORMAT fmt = is_uint ? DXGI_FORMAT_R32G32B32A32_UINT : DXGI_FORMAT_R32G32B32A32_FLOAT;
  const D3D12_CPU_DESCRIPTOR_HANDLE cpu{host.cpu(slot)};
  if (uav) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format = (base == 11) ? DXGI_FORMAT_R32_TYPELESS : fmt;
    switch (base) {
      case 11:
        d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        d.Buffer = {0, 1, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW};
        break;
      case 10:
        d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        d.Buffer = {0, 1, 0, 0, D3D12_BUFFER_UAV_FLAG_NONE};
        break;
      case 1: d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1D; break;
      case 3: d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D; d.Texture3D = {0, 0, 1}; break;
      case 6: d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1DARRAY; d.Texture1DArray = {0, 0, 1}; break;
      case 4:
      case 7:
      case 8: d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY; d.Texture2DArray = {0, 0, 1, 0}; break;
      default: d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; break;
    }
    dev->CreateUnorderedAccessView(nullptr, nullptr, &d, cpu);
  } else {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Format = (base == 11) ? DXGI_FORMAT_R32_TYPELESS : fmt;
    switch (base) {
      case 11:
        d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        d.Buffer = {0, 1, 0, D3D12_BUFFER_SRV_FLAG_RAW};
        break;
      case 10:
        d.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        d.Buffer = {0, 1, 0, D3D12_BUFFER_SRV_FLAG_NONE};
        break;
      case 1: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1D; d.Texture1D = {0, 1, 0.0f}; break;
      case 3: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D; d.Texture3D = {0, 1, 0.0f}; break;
      case 4: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE; d.TextureCube = {0, 1, 0.0f}; break;
      case 5: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS; break;
      case 6: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1DARRAY; d.Texture1DArray = {0, 1, 0, 1, 0.0f}; break;
      case 7: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY; d.Texture2DArray = {0, 1, 0, 1, 0, 0.0f}; break;
      case 8: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY; d.TextureCubeArray = {0, 1, 0, 1, 0.0f}; break;
      default: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; d.Texture2D = {0, 1, 0, 0.0f}; break;
    }
    dev->CreateShaderResourceView(nullptr, &d, cpu);
  }
  host.set_shift(slot, 0);
}

std::optional<u32> promoted_null_slot(State& st, const descriptor::host::HostHeap& host, usize heap_key, bool uav,
                                      u8 encoded_shape) {
  if (!uav && encoded_shape == 2) return host.title_null();
  const u64 key = (static_cast<u64>(heap_key) & 0x00FF'FFFF'FFFF'FFFFull) ^ (u64{uav ? 1u : 0u} << 63) ^
                  (u64{encoded_shape} << 55);
  if (const auto it = st.promoted_null_slots.find(key); it != st.promoted_null_slots.end()) return it->second;
  const auto slot = host.dynamic(1);
  if (!slot) return std::nullopt;
  st.dynamic.emplace_back(heap_key, *slot, 1u);
  write_promoted_null(host, *slot, uav, encoded_shape);
  st.promoted_null_slots.emplace(key, *slot);
  return *slot;
}

// The asks of bind, of the layer's modules and the hooks of those not
// ported yet (host.rs's HostList, rt.rs, cardzones.rs).
struct BindReal {
  using Heap = ID3D12DescriptorHeap*;
  const DrawHooks& h = draw_hooks();

  static descriptor::host::MemoScope memo_scope(const HostList* list) {
    return descriptor::host::memo_scope(reinterpret_cast<usize>(list));
  }
  bool pass_state_left(const HostList* list) const {
    return h.host_list_pass_state_left != nullptr && h.host_list_pass_state_left(list);
  }
  bool draws_by_pipeline() const { return h.cardzones_draws_by_pipeline != nullptr && h.cardzones_draws_by_pipeline(); }
  template <class F>
  void mark(const HostList* list, u64 what, F&& name) const {
    if (h.cardzones_mark == nullptr) return;
    using Fn = std::remove_reference_t<F>;
    h.cardzones_mark(list, what, [](const void* c) -> std::string { return (*static_cast<const Fn*>(c))(); }, &name);
  }
  std::string pipeline_name(const pipeline::HostPipeline& p) const {
    return h.cardzones_pipeline != nullptr ? h.cardzones_pipeline(p) : p.name;
  }
  template <class T>
  static usize id(T* object) noexcept {
    return reinterpret_cast<usize>(object);
  }
  static void cast_use_clear() noexcept { cast_use().clear(); }
  static std::optional<Heap> heap_host(usize heap) {
    const descriptor::host::HostHeap* host = descriptor::host_heap(descriptor::heap_of(reinterpret_cast<object::This>(heap)));
    if (host == nullptr) return std::nullopt;
    return host->heap();
  }
  // HostList::keep holds any host object (the Rust's keep takes an
  // Interface and holds it as an IUnknown).
  template <class T>
  static void keep(const HostList* list, T* object) {
    if (const auto f = list::list_hooks().host_list_keep) f(list, reinterpret_cast<ID3D12Resource*>(object));
  }
  void descriptor_heaps(const HostList* list, std::span<const Heap> heaps) const {
    if (h.descriptor_heaps != nullptr) h.descriptor_heaps(list, heaps);
  }
  void root_signature(const HostList* list, bool compute, ID3D12RootSignature* root) const {
    if (h.root_signature != nullptr) h.root_signature(list, compute, root);
  }
  void pipeline_state(const HostList* list, ID3D12PipelineState* pso) const {
    if (h.pipeline_state != nullptr) h.pipeline_state(list, pso);
  }
  void used_pipeline(const HostList* list, const std::string& name) const {
    if (h.host_list_used_pipeline != nullptr) h.host_list_used_pipeline(list, name);
  }
  void walks_bound(const std::string& hash) const {
    if (h.rt_walks_bound != nullptr) h.rt_walks_bound(hash);
  }
  bool heap_structures(const HostList* list, const std::string& hash) const {
    return h.rt_heap_structures != nullptr && h.rt_heap_structures(list, hash);
  }
  void walks_unbuilt(const std::string& hash) const {
    if (h.rt_walks_unbuilt != nullptr) h.rt_walks_unbuilt(hash);
  }
  static void set_stores(bool value) noexcept { stores() = value; }
  static std::optional<u64> table_lists(State& st, const HostList* list, const pipeline::Translated& t,
                                        const pipeline::Plan& plan, bool compute,
                                        std::vector<std::pair<u8, u32>>& made) {
    return draw::table_lists(st, list, t, plan, compute, made);
  }
  static void sampler_tables(const State& st, const HostList* list, std::span<const shader::UsedResource> used,
                             bool compute) {
    draw::sampler_tables(st, list, used, compute);
  }
  static u32 table_word(const State& st, bool compute, u8 slot, u32 dword,
                        std::span<const std::pair<u8, u32>> made) {
    using namespace shader::resource;
    static_assert(kIndexMask + 1 == descriptor::host::kUncappedViews);
    const bool packed = (dword & kRequestBias) != 0;
    if (const auto word = direct_table_word(st, compute, slot, dword & ~kRequestBias, made)) {
      if (!packed || (*word & shader::emit::shader::kConstantsInHeap)) return *word;
      // Both staged and list-owned slots remain alive until the list ends.
      // Resolve after per-stage substitutions, separately for every bind.
      const auto heap = st.heaps[0];
      if (heap && *word <= kIndexMask) {
        const auto* host = descriptor::host_heap(descriptor::heap_of(reinterpret_cast<object::This>(heap)));
        if (host) return pack_bias(*word, host->held_shift(*word));
      }
    }
    static std::once_flag flag;
    warn_once(flag, "draw: unbound direct table entry, using the null view");
    return shader::emit::shader::view_title_limit();
  }
  static std::optional<TableRoot> table_root(State& st, const HostList* list, bool compute,
                                             const shader::resource::TableCbv& view,
                                             std::span<const std::pair<u8, u32>> made) {
    const auto& slots = st.table_slots[compute ? 1 : 0];
    if (view.slot < slots.size() && std::ranges::any_of(made, [&](auto m) { return m.first == view.slot; })) {
      const auto& d = slots[view.slot].described;
      const At at = d.kind == Described::Kind::Persistent ? At{true, static_cast<u32>(d.value)} : At{false, view.slot};
      const Built& b = built_ref(st, compute, at);
      const u32 k = view.dword / 8;
      if (const auto it = b.constants.find(k); it != b.constants.end() && k < b.words.size())
        return draw::root_view(list, b.words[k], it->second, view);
    }
    // Null view or an entry beyond the table.
    return draw::root_view(list, 0, TableConstants{}, view);
  }
  static u32 view_bias(State& st, bool compute, u8 slot) {
    return draw::view_bias(st.roots_ref(compute), st.upload_blocks, slot,
                           [&](u64 address) { return st.memo.find(address, 1, Asker::ViewBias); });
  }
  std::optional<std::pair<u64, u64>> rt_structure(const HostList* list, std::optional<u64> title,
                                                  const std::string& hash, u32 view) const {
    return h.rt_structure != nullptr ? h.rt_structure(list, title, hash, view) : std::nullopt;
  }
  static std::optional<u64> heap_buffers(State& st, const HostList* list) { return draw::heap_buffers(st, list); }
  static std::optional<u64> view_shifts(State& st, const HostList* list) { return draw::view_shifts(st, list); }
  static bool root_srv_at(State& st, const HostList* list, std::optional<u64> gpu, u32 param, bool compute) {
    return draw::root_srv_at(st.sent, list, gpu, param, compute);
  }
  static std::optional<u64> root_srv(State& st, const HostList* list, u64 address, u64 size, bool biased) {
    return draw::root_srv(st, list, address, size, biased);
  }
  static std::optional<u64> root_view(State& st, const HostList* list, u64 address, u64 size) {
    return draw::root_view(list, st.memo, address, size);
  }
  std::optional<u64> rt_pool() const { return h.rt_pool != nullptr ? h.rt_pool() : std::nullopt; }
  std::optional<u64> rt_counters() const { return h.rt_counters != nullptr ? h.rt_counters() : std::nullopt; }
  static bool root_uav(State& st, const HostList* list, std::optional<u64> address, u32 param, bool compute,
                       bool writes) {
    return draw::root_uav(st, list, address, param, compute, writes);
  }
  static bool bind_promoted(State& st, const HostList* list, const pipeline::Stage& stage, bool compute,
                            std::span<const std::pair<u8, u32>> made, u32& promoted_shifts) {
    const auto zeros_gpu = [&]() -> std::optional<u64> {
      return draw_hooks().shadow_zeros ? draw_hooks().shadow_zeros() : std::nullopt;
    };
    const auto& slots = st.table_slots[compute ? 1 : 0];
    const auto built_for = [&](u8 tslot) -> const Built* {
      if (tslot >= slots.size()) return nullptr;
      if (!std::ranges::any_of(made, [&](auto m) { return m.first == tslot; })) return nullptr;
      const auto& d = slots[tslot].described;
      const At at = d.kind == Described::Kind::Persistent ? At{true, static_cast<u32>(d.value)} : At{false, tslot};
      return &built_ref(st, compute, at);
    };

    // 1. Promoted root CBVs (b128+, space1): 256-byte-aligned GPU VA.
    for (const auto& [tslot, entry, param] : stage.promoted_cbvs) {
      std::optional<u64> gpu;
      if (const Built* b = built_for(tslot)) {
        if (const auto it = b->constants.find(entry); it != b->constants.end() && entry < b->words.size()) {
          const TableConstants& src = it->second;
          if (src.size > 0) {
            ID3D12Resource* buffer = static_cast<ID3D12Resource*>(src.buffer.get());
            u64 offset = src.offset;
            std::optional<heapfeed::CardBuffer> card;
            if (b->words[entry] & shader::emit::shader::kConstantsInHeap) {
              card = heapfeed::card_buffer();
              if (card) {
                buffer = card->buffer.get();
                offset = u64{b->words[entry] & 0x0fff'ffffu} << 4;
              } else {
                buffer = nullptr;
              }
            }
            if (buffer != nullptr) {
              const u64 width = buffer->GetDesc().Width;
              const u64 end = card ? std::min(width, card->len) : width;
              if (offset < end) {
                const u64 room = end - offset;
                const u64 raw_gpu = buffer->GetGPUVirtualAddress() + offset;
                const u64 padded = std::min<u64>(65536, std::max<u64>(256, (u64{src.size} + 255u) & ~255ull));
                if ((raw_gpu & 255u) == 0 && room >= padded) {
                  gpu = raw_gpu;
                } else {
                  const u64 valid = std::min({u64{src.size}, room, padded});
                  gpu = list->padded_constants(buffer, offset, valid, padded);
                }
              }
            }
          }
        }
      }
      if (!gpu) {
        if (const auto table = root_table(st, compute, tslot)) {
          if (const auto view = descriptor::view(*table + u64{entry} * 32)) {
            u64 addr = 0;
            u64 sz = 0;
            if (const auto* c = std::get_if<descriptor::Constant>(&*view)) {
              addr = c->address;
              sz = c->size;
            } else if (const auto range = descriptor::host::buffer_range(*view)) {
              addr = range->first;
              sz = range->second;
            }
            if (addr != 0) {
              if (const auto block = st.upload_view(list, addr)) {
                const u64 at = std::get<2>(*block);
                if (at % 256 == 0) gpu = at;
              }
              if (!gpu) gpu = draw::root_view(list, st.memo, addr, sz);
            }
          }
        }
      }
      if (!gpu) gpu = zeros_gpu();
      if (!gpu) return false;
      st.sent.set(list, compute, param, Arg::Cbv, *gpu);
    }

    // 2. Promoted root SRVs (t128+, space1): 16-byte-aligned GPU VA + 2-bit shift at bits [srv_idx*2 .. +1].
    for (const auto& [srv_idx, tslot, entry, max_bytes, param] : stage.promoted_srvs) {
      std::optional<u64> gpu;
      u32 shift_2bit = 0;
      if (const auto table = root_table(st, compute, tslot)) {
        if (const auto view = descriptor::view(*table + u64{entry} * 32)) {
          if (const auto range = descriptor::host::buffer_range(*view)) {
            const u64 address = range->first;
            const u64 size = std::max<u64>(range->second, max_bytes);
            if (address >= 0x10000) {
              if (st.in_upload_block(address)) {
                if (const auto uv = st.upload_view(list, address)) {
                  const u64 raw_gpu = std::get<2>(*uv);
                  const u64 bias = std::get<1>(*uv) & 15u;
                  gpu = raw_gpu - bias;
                  shift_2bit = static_cast<u32>((bias >> 2) & 3u);
                }
              } else if (const auto s = st.memo.find(address, 1, Asker::RootSrv)) {
                const u64 left = s->left(address);
                draw::refresh_root_srv(list, s, address, size, left);
                const u64 base = draw_hooks().buffer_gpu ? draw_hooks().buffer_gpu(s->buffer) : 0;
                const u64 raw_gpu = s->gpu(address);
                const u64 bias = (raw_gpu - base) & 15u;
                gpu = raw_gpu - bias;
                shift_2bit = static_cast<u32>((bias >> 2) & 3u);
              }
            }
          }
        }
      }
      if (!gpu) {
        gpu = zeros_gpu();
        shift_2bit = 0;
      }
      if (!gpu) return false;
      if (srv_idx < 16) promoted_shifts |= (shift_2bit << (srv_idx * 2));
      st.sent.set(list, compute, param, Arg::Srv, *gpu);
    }

    // 3-6. Descriptor-table promoted SRVs, SRV bundle, UAVs, UAV bundle (all in bound view heap heaps[0]).
    const bool need_view_heap = !stage.promoted_table_srvs.empty() || stage.promoted_bundle.has_value() ||
                                !stage.promoted_table_uavs.empty() || stage.promoted_uav_bundle.has_value();
    if (need_view_heap) {
      if (st.heaps[0] == 0) return false;
      const auto& heap = descriptor::heap_of(reinterpret_cast<object::This>(st.heaps[0]));
      const auto* host = descriptor::host_heap(heap);
      if (host == nullptr) return false;
      const usize heap_key = descriptor::heap_key(heap);
      const u32 title_null = host->title_null();

      const auto bind_single_table = [&](u8 shift_idx, u8 tslot, u32 entry, u8 shape, u32 param, bool uav) -> bool {
        const auto word = direct_table_word(st, compute, tslot, entry * 8, made);
        if (word && *word != title_null && (*word & shader::emit::shader::kConstantsInHeap) == 0 &&
            *word < descriptor::host::kUncappedViews) {
          if (shift_idx < 16) {
            const u32 sh = (u32{host->held_shift(*word)} >> 2) & 3u;
            promoted_shifts |= (sh << (shift_idx * 2));
          }
          st.sent.set(list, compute, param, Arg::Table, host->gpu_handle(*word));
          return true;
        }
        const auto null_slot = promoted_null_slot(st, *host, heap_key, uav, shape);
        if (!null_slot) return false;
        st.sent.set(list, compute, param, Arg::Table, host->gpu_handle(*null_slot));
        return true;
      };

      for (const auto& [shift_idx, tslot, entry, shape, param] : stage.promoted_table_srvs) {
        if (!bind_single_table(shift_idx, tslot, entry, shape, param, false)) return false;
      }
      for (const auto& [shift_idx, tslot, entry, shape, param] : stage.promoted_table_uavs) {
        if (!bind_single_table(shift_idx, tslot, entry, shape, param, true)) return false;
      }

      const auto bind_bundle = [&](const pipeline::BundlePlan& bundle, bool uav) -> bool {
        if (bundle.count == 0) return true;
        const auto base = host->dynamic(bundle.count);
        if (!base) return false;
        st.dynamic.emplace_back(heap_key, *base, bundle.count);
        for (u32 i = 0; i < bundle.count; ++i) write_promoted_null(*host, *base + i, uav, 2);
        for (const auto& [reg_offset, shift_idx, tslot, entry, shape] : bundle.entries) {
          const u32 dst = *base + reg_offset;
          bool bound = false;
          if (const auto table = root_table(st, compute, tslot)) {
            if (const auto view = descriptor::view(*table + u64{entry} * 32)) {
              descriptor::host::Kept kept = host->make_held(dst, *view);
              if (kept) {
                keep(list, kept.get());
                bound = true;
              }
            }
          }
          if (!bound) {
            write_promoted_null(*host, dst, uav, shape);
          } else if (shift_idx < 16) {
            const u32 sh = (u32{host->held_shift(dst)} >> 2) & 3u;
            promoted_shifts |= (sh << (shift_idx * 2));
          }
        }
        st.sent.set(list, compute, bundle.param, Arg::Table, host->gpu_handle(*base));
        return true;
      };

      if (stage.promoted_bundle && !bind_bundle(*stage.promoted_bundle, false)) return false;
      if (stage.promoted_uav_bundle && !bind_bundle(*stage.promoted_uav_bundle, true)) return false;
    }

    // 7. Promoted sampler tables (s0+ space2, in bound sampler heap heaps[1]).
    if (!stage.promoted_samplers.empty()) {
      if (st.heaps[1] == 0) return false;
      const auto& sheap = descriptor::heap_of(reinterpret_cast<object::This>(st.heaps[1]));
      const auto* shost = descriptor::host_heap(sheap);
      if (shost == nullptr) return false;
      for (const auto& [tslot, first_entry, count, param] : stage.promoted_samplers) {
        const auto table = root_table(st, compute, tslot);
        if (!table) return false;
        const u64 base_handle = *table + u64{first_entry} * 32;
        const auto idx = descriptor::index_of(sheap, base_handle);
        if (!idx) return false;
        for (u32 i = 0; i < count; ++i) {
          (void)shost->mirror(*idx + i, base_handle + u64{i} * 32, true);
        }
        st.sent.set(list, compute, param, Arg::Table, shost->gpu_handle(*idx));
      }
    }

    return true;
  }

  static void once_lists() {
    static std::once_flag flag;
    warn_once(flag,
              "draw: dropped, its tables' lists could not be made (a table nothing described, no scratch memory or "
              "no free slot)");
  }
  static void once_memory() {
    static std::once_flag flag;
    warn_once(flag, "draw: dropped, its shader reads title memory by address and no view heap holds its views");
  }
  static void once_strides() {
    static std::once_flag flag;
    warn_once(flag, "view heap: a shader picks buffers from one that is not set");
  }
  static void once_shifts() {
    static std::once_flag flag;
    warn_once(flag, "view heap: a shader reads buffers through one that is not set");
  }
  static void once_unset_read(u8 slot) {
    static std::once_flag flag;
    warn_once(flag, std::format("root view: a shader reads one the title did not set slot={}", slot));
  }
  static void once_positions(u8 slot) {
    static std::once_flag flag;
    warn_once(flag, std::format("dispatch: dropped, its shader reads positions the host side does not have (or its "
                                "structure view is not bound) slot={}",
                                slot));
  }
  static void once_unset_write(u8 slot) {
    static std::once_flag flag;
    warn_once(flag, std::format("root view: a shader writes through one the title did not set slot={}", slot));
  }
};

}  // namespace

bool bind(State& state, const HostList* list, const pipeline::HostPipeline& p, bool compute) {
  BindReal a;
  return bind_by(a, state, list, p, compute);
}

}  // namespace larp::gpu::draw
