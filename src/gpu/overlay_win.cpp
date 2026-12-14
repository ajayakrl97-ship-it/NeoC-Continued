// overlay.rs on the host: what each place shows, and the copies and the
// blend of the drawn panels into the back buffer.
#include "larp/gpu/overlay.h"

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <mutex>
#include <variant>

#include "larp/core/log.h"
#include "larp/gpu/hdr.h"
#include "larp/gpu/overlay_perf.h"
#include "larp/gpu/planes.h"
#include "larp/gpu/present_hooks.h"

namespace larp::gpu::overlay {

namespace {

constexpr std::string_view kModule = "larp_gpu::overlay";

// A place a panel is drawn at, each with a panel of its own: the middle of
// the output (the menu's), its corner and the middle of its top.
enum class Place : u8 { Middle = 0, Corner = 1, Top = 2 };
constexpr std::array<Place, 3> kPlaces = {Place::Middle, Place::Corner, Place::Top};

// What a place shows: a panel of text, or a picture painted by its owner.
using Content = std::variant<Panel, Painter>;

// A place's panel: whether it shows, and the panel with its number (one more
// at each show, over all places).
struct Slot {
  std::atomic<bool> shown{false};
  std::mutex lock;
  std::optional<std::pair<u64, Content>> panel;
};
std::array<Slot, 3> g_slots;
// Whether any panel shows: the one thing the present reads while none does.
std::atomic<bool> g_shown{false};
// Held while a place's flag and g_shown change together, so that one place
// hiding does not clear g_shown while another is being shown.
std::mutex g_changing;
std::atomic<u64> g_number{0};

void put_content(Place place, Content content) {
  Slot& slot = g_slots[static_cast<usize>(place)];
  const u64 number = g_number.fetch_add(1, std::memory_order_relaxed) + 1;
  {
    const std::lock_guard guard(slot.lock);
    slot.panel.emplace(number, std::move(content));
  }
  const std::lock_guard changing(g_changing);
  slot.shown.store(true, std::memory_order_release);
  g_shown.store(true, std::memory_order_release);
}

void take_away(Place place) {
  const std::lock_guard changing(g_changing);
  g_slots[static_cast<usize>(place)].shown.store(false, std::memory_order_release);
  bool any = false;
  for (const Slot& s : g_slots) any = any || s.shown.load(std::memory_order_acquire);
  g_shown.store(any, std::memory_order_release);
}

// A place's drawn panel: an upload buffer laid out as a texture of the back
// buffer's format, for one output, and the number of the panel in it. A
// changed panel is drawn into a new buffer; the one before lives on with the
// lists that copy from it.
struct Output {
  u32 width = 0;
  u32 height = 0;
  u32 format = 0;
  std::pair<u32, u32> squeeze;
  bool operator==(const Output&) const = default;
};
struct Drawn {
  Output output;
  ID3D12Resource* buffer = nullptr;  // owned
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  u64 number = 0;
  // How far the picture stands in from the output's edges (the corner's).
  u32 inset = 0;
  // The buffer holds RGBA blended over the frame, not a texture copied.
  bool blend = false;
};
struct DrawnSlot {
  std::mutex lock;
  std::optional<Drawn> drawn;
};
std::array<DrawnSlot, 3> g_drawn;

void let_go(std::optional<Drawn>& drawn) {
  if (drawn && drawn->buffer != nullptr) drawn->buffer->Release();
  drawn.reset();
}

// Between the corner's panel and the output's edges, before scaling.
constexpr u32 kCornerInset = 16;

f32 corner_scale(u32 back_height) {
  const auto dpi = present::present_hooks().host_shown_dpi;
  const auto got = dpi != nullptr ? dpi() : std::nullopt;
  const auto [d, client_height] = got.value_or(std::pair<u32, u32>{96, back_height});
  return detail::corner_scale_of(d, client_height, back_height);
}

bool traditional_cjk() {
  const auto language = present::present_hooks().i18n_language;
  return language != nullptr && language() == "zh-TW";
}

// The panel to draw at `place`: its number, its picture and how far it
// stands in (`draw` gives them, or none if the panel does not fit), unless
// it is the one numbered `drawn`. Drawn outside the place's lock, which show
// takes.
struct Made {
  u64 number;
  detail::Picture picture;
  u32 inset;
};
template <class Draw>
std::optional<Made> picture(Place place, u64 drawn, std::pair<u32, u32> output, std::pair<f32, f32> squeeze_by,
                            Draw draw) {
  u64 number = 0;
  Content content;
  {
    Slot& slot = g_slots[static_cast<usize>(place)];
    const std::lock_guard guard(slot.lock);
    if (!slot.panel) return std::nullopt;
    if (slot.panel->first == drawn) return std::nullopt;
    number = slot.panel->first;
    content = slot.panel->second;
  }
  if (const Panel* panel = std::get_if<Panel>(&content)) {
    auto made = draw(*panel);
    if (!made) return std::nullopt;
    return Made{number, std::move(made->first), made->second};
  }
  const Painter* const held = std::get_if<Painter>(&content);
  if (held == nullptr || !*held || !**held) return std::nullopt;
  const Painter& paint = *held;
  auto painted = (*paint)(output.first, output.second);
  if (!painted) return std::nullopt;
  if (painted->width == 0 || painted->height == 0 || painted->pixels.size() != usize{painted->width} * painted->height)
    return std::nullopt;
  detail::Picture pic;
  pic.width = painted->width;
  pic.height = painted->height;
  pic.pixels.reserve(painted->pixels.size());
  for (const auto& p : painted->pixels) pic.pixels.push_back({p[0], p[1], p[2]});
  pic.rgba = std::move(painted->pixels);
  return Made{number, detail::squeeze(std::move(pic), squeeze_by.first, squeeze_by.second), 0};
}

// A painted picture blended over the back buffer by each pixel's alpha: one
// triangle whose pixel shader reads the picture from an upload buffer.
namespace blend {

constexpr std::string_view kSource =
#include "overlay_blend_source.inc"
    ;

struct MadePipeline {
  u32 format;
  ID3D12PipelineState* pipeline;  // null: refused
};
struct Pass {
  ID3D12RootSignature* root = nullptr;
  std::vector<u8> vs;
  std::vector<u8> ps;
  std::mutex lock;
  std::vector<MadePipeline> made;
};

Pass* pass(ID3D12Device* device) {
  static Pass the_pass;
  static const bool ok = [&] {
    const auto compile = present::present_hooks().host_compile;
    HRESULT hr = E_NOTIMPL;
    if (compile != nullptr) {
      auto vs = compile(kSource, "corner", "vs_5_1");
      auto ps = vs ? compile(kSource, "shade", "ps_5_1") : std::nullopt;
      hr = E_FAIL;
      if (vs && ps) {
        the_pass.vs = std::move(*vs);
        the_pass.ps = std::move(*ps);
        // The root signature is inside the pixel shader.
        hr = device->CreateRootSignature(0, the_pass.ps.data(), the_pass.ps.size(), IID_PPV_ARGS(&the_pass.root));
      }
    }
    if (FAILED(hr))
      log_text(Level::Warn, kModule,
               std::format("overlay: no blend pass, the menu is drawn solid error={:#010x}", static_cast<u32>(hr)));
    return SUCCEEDED(hr);
  }();
  return ok ? &the_pass : nullptr;
}

ID3D12PipelineState* pipeline(ID3D12Device* device, Pass& p, u32 format) {
  const std::lock_guard guard(p.lock);
  for (const MadePipeline& m : p.made)
    if (m.format == format) return m.pipeline;
  D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
  desc.pRootSignature = p.root;
  desc.VS = {p.vs.data(), p.vs.size()};
  desc.PS = {p.ps.data(), p.ps.size()};
  D3D12_RENDER_TARGET_BLEND_DESC& target = desc.BlendState.RenderTarget[0];
  target.BlendEnable = TRUE;
  target.SrcBlend = D3D12_BLEND_SRC_ALPHA;
  target.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
  target.BlendOp = D3D12_BLEND_OP_ADD;
  target.SrcBlendAlpha = D3D12_BLEND_ZERO;
  target.DestBlendAlpha = D3D12_BLEND_ONE;
  target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
  target.RenderTargetWriteMask = 0x7;
  desc.SampleMask = ~0u;
  desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
  desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
  desc.RasterizerState.DepthClipEnable = TRUE;
  desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
  desc.NumRenderTargets = 1;
  desc.RTVFormats[0] = static_cast<DXGI_FORMAT>(format);
  desc.SampleDesc = {1, 0};
  ID3D12PipelineState* made = nullptr;
  const HRESULT hr = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&made));
  if (FAILED(hr)) {
    made = nullptr;
    log_text(Level::Warn, kModule,
             std::format("overlay: no blend pipeline for this format error={:#010x} format={}", static_cast<u32>(hr),
                         format));
  }
  p.made.push_back({format, made});
  return made;
}

bool takes(u32 format) { return detail::texel_of(format).has_value(); }

// Whether a picture can be blended over a back buffer of `format`.
bool ready(ID3D12Device* device, u32 format) {
  if (!takes(format)) return false;
  Pass* const p = pass(device);
  return p != nullptr && pipeline(device, *p, format) != nullptr;
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = resource;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = before;
  b.Transition.StateAfter = after;
  return b;
}

// Records `picture` (RGBA rows `pitch` bytes apart, `size` pixels) blended
// over `back` (a copy destination, left so) at `at`.
bool draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* back, u32 format, u32 width, u32 height,
          ID3D12Resource* picture, u32 pitch, std::pair<u32, u32> at, std::pair<u32, u32> size) {
  if (!takes(format) || at.first >= width || at.second >= height) return false;
  Pass* const p = pass(device);
  if (p == nullptr) return false;
  ID3D12PipelineState* const state = pipeline(device, *p, format);
  if (state == nullptr) return false;
  const auto rtv_of = present::present_hooks().host_rtv;
  const D3D12_CPU_DESCRIPTOR_HANDLE rtv{rtv_of != nullptr ? rtv_of(0, back) : 0};
  const std::array<u32, 8> words = detail::blend_words(format, hdr::hdr_active(), hdr::paper_white(), at, pitch, size);
  const D3D12_RECT rect{static_cast<LONG>(at.first), static_cast<LONG>(at.second),
                        static_cast<LONG>(std::min(at.first + size.first, width)),
                        static_cast<LONG>(std::min(at.second + size.second, height))};
  D3D12_RESOURCE_BARRIER barrier = transition(back, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
  list->ResourceBarrier(1, &barrier);
  list->SetGraphicsRootSignature(p->root);
  list->SetPipelineState(state);
  list->SetGraphicsRoot32BitConstants(0, 8, words.data(), 0);
  list->SetGraphicsRootShaderResourceView(1, picture->GetGPUVirtualAddress());
  list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
  const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height), 0.0f, 1.0f};
  list->RSSetViewports(1, &vp);
  list->RSSetScissorRects(1, &rect);
  list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  list->DrawInstanced(3, 1, 0, 0);
  barrier = transition(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
  list->ResourceBarrier(1, &barrier);
  return true;
}

}  // namespace blend

// The painted picture in `d`, blended over the middle of the output (or in
// the corner). The buffer with a reference of the caller's, or null.
ID3D12Resource* blended(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* back, u32 format,
                        u32 width, u32 height, const Drawn& d, Place place) {
  if (d.buffer == nullptr) return nullptr;
  const D3D12_SUBRESOURCE_FOOTPRINT& f = d.footprint.Footprint;
  if (f.Width > width || f.Height > height) return nullptr;
  const std::pair<u32, u32> at =
      place == Place::Corner ? panels::place({f.Width, f.Height}, {width, height}, (14 * height + 940) / 941)
      : place == Place::Top  ? std::pair<u32, u32>{(width - f.Width) / 2, (24 * height + 940) / 941}
                             : std::pair<u32, u32>{(width - f.Width) / 2, (height - f.Height) / 2};
  if (!blend::draw(device, list, back, format, width, height, d.buffer, f.RowPitch, at, {f.Width, f.Height}))
    return nullptr;
  d.buffer->AddRef();
  return d.buffer;
}

// record for the panel at `place`.
ID3D12Resource* record_one(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* back, u32 format,
                           detail::Texel texel, u32 width, u32 height, Place place) {
  DrawnSlot& slot = g_drawn[static_cast<usize>(place)];
  const std::lock_guard guard(slot.lock);
  const auto viewport = planes::aspect_viewport({width, height});
  const auto sq = detail::squeeze_of(
      width, height, viewport ? std::optional(std::pair<f32, f32>{viewport->width, viewport->height}) : std::nullopt);
  const Output output{width, height, format, sq};
  if (slot.drawn && slot.drawn->output != output) let_go(slot.drawn);
  if (!slot.drawn) slot.drawn = Drawn{output, nullptr, {}, 0, 0, false};
  Drawn& d = *slot.drawn;
  const f32 fx = static_cast<f32>(sq.first) / 4096.0f, fy = static_cast<f32>(sq.second) / 4096.0f;
  const auto draw = [&](const Panel& panel) -> std::optional<std::pair<detail::Picture, u32>> {
    if (place == Place::Middle) {
      const u32 s = detail::scale(panel, width, height);
      if (s == 0) return std::nullopt;
      return std::pair{detail::squeeze(detail::raster(panel, detail::Look::menu(s), traditional_cjk()), fx, fy), 0u};
    }
    const detail::Look look = detail::Look::corner(corner_scale(height));
    const auto [w, h] = detail::size(panel, look);
    if (look.px(w + 2 * kCornerInset) > width || look.px(h + 2 * kCornerInset) > height) return std::nullopt;
    return std::pair{detail::squeeze(detail::raster(panel, look, traditional_cjk()), fx, fy), look.px(kCornerInset)};
  };
  if (auto made = picture(place, d.number, {width, height}, {fx, fy}, draw)) {
    const detail::Picture& pic = made->picture;
    const auto upload = present::present_hooks().host_upload_buffer;
    if (pic.rgba && blend::ready(device, format)) {
      const u64 pitch = u64{pic.width} * 4;
      const auto buffer = upload != nullptr ? upload(pitch * pic.height) : std::nullopt;
      if (!buffer) return nullptr;
      std::memcpy(buffer->data, pic.rgba->data(), pic.rgba->size() * 4);
      if (d.buffer != nullptr) d.buffer->Release();
      d.buffer = buffer->resource;
      d.footprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, pic.width, pic.height, 1, static_cast<UINT>(pitch)}};
      d.number = made->number;
      d.inset = 0;
      d.blend = true;
      return blended(device, list, back, format, width, height, d, place);
    }
    d.blend = false;
    const u64 align = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
    const u64 pitch = (u64{pic.width} * detail::texel_bytes(texel) + align - 1) / align * align;
    const auto buffer = upload != nullptr ? upload(pitch * pic.height) : std::nullopt;
    if (!buffer) return nullptr;
    detail::encode(pic, texel, buffer->data, static_cast<usize>(pitch));
    if (d.buffer != nullptr) d.buffer->Release();
    d.buffer = buffer->resource;
    d.footprint = {0, {static_cast<DXGI_FORMAT>(format), pic.width, pic.height, 1, static_cast<UINT>(pitch)}};
    d.number = made->number;
    d.inset = made->inset;
  }
  if (d.blend) return blended(device, list, back, format, width, height, d, place);
  if (d.buffer == nullptr) return nullptr;
  const D3D12_SUBRESOURCE_FOOTPRINT& f = d.footprint.Footprint;
  const u32 inset = d.inset;
  if (f.Width + inset > width || f.Height + inset > height) return nullptr;
  std::pair<u32, u32> at;
  switch (place) {
    case Place::Middle:
      at = {(width - f.Width) / 2, (height - f.Height) / 2};
      break;
    case Place::Corner:
      at = panels::place({f.Width, f.Height}, {width, height}, inset);
      break;
    case Place::Top:
      at = {(width - f.Width) / 2, inset};
      break;
  }
  D3D12_TEXTURE_COPY_LOCATION from{};
  from.pResource = d.buffer;
  from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  from.PlacedFootprint = d.footprint;
  D3D12_TEXTURE_COPY_LOCATION to{};
  to.pResource = back;
  to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  to.SubresourceIndex = 0;
  list->CopyTextureRegion(&to, at.first, at.second, 0, &from, nullptr);
  d.buffer->AddRef();
  return d.buffer;
}

}  // namespace

void show(Panel panel) { put_content(Place::Middle, std::move(panel)); }
void show_painted(Painter painter) { put_content(Place::Middle, std::move(painter)); }
void hide() { take_away(Place::Middle); }
void show_painted_in_corner(Painter painter) { put_content(Place::Corner, std::move(painter)); }
void show_in_corner(Panel panel) { put_content(Place::Corner, std::move(panel)); }
void hide_corner() { take_away(Place::Corner); }
void show_at_top(Panel panel) { put_content(Place::Top, std::move(panel)); }
void show_painted_at_top(Painter painter) { put_content(Place::Top, std::move(painter)); }
void hide_top() { take_away(Place::Top); }

bool shown() noexcept { return g_shown.load(std::memory_order_acquire); }

std::vector<ID3D12Resource*> record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* back,
                                    u32 format, u32 width, u32 height) {
  std::vector<ID3D12Resource*> buffers;
  const auto texel = detail::texel_of(format);
  if (!texel) return buffers;
  for (const Place place : kPlaces) {
    if (!g_slots[static_cast<usize>(place)].shown.load(std::memory_order_acquire)) continue;
    if (ID3D12Resource* const buffer = record_one(device, list, back, format, *texel, width, height, place))
      buffers.push_back(buffer);
  }
  return buffers;
}

namespace detail {

std::string_view blend_source() noexcept { return blend::kSource; }

void reset() {
  for (Slot& slot : g_slots) {
    const std::lock_guard guard(slot.lock);
    slot.panel.reset();
    slot.shown.store(false, std::memory_order_release);
  }
  g_shown.store(false, std::memory_order_release);
  g_number.store(0, std::memory_order_relaxed);
  for (DrawnSlot& slot : g_drawn) {
    const std::lock_guard guard(slot.lock);
    let_go(slot.drawn);
  }
}

std::optional<std::pair<u64, std::optional<Panel>>> at_place(usize place) {
  Slot& slot = g_slots[place % g_slots.size()];
  const std::lock_guard guard(slot.lock);
  if (!slot.panel) return std::nullopt;
  const Panel* panel = std::get_if<Panel>(&slot.panel->second);
  return std::pair{slot.panel->first, panel != nullptr ? std::optional(*panel) : std::nullopt};
}

}  // namespace detail

}  // namespace larp::gpu::overlay
