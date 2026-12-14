// Pure C++ port of crates/larp-gpu/src/rrview.rs (Neo RR F11 debug views of DLSS inputs & guides).
#include "larp/gpu/rr_bridge.h"

#include <windows.h>
#include <d3d12.h>
#include <d3dcommon.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "larp/core/log.h"
#include "larp/gpu/cardzones.h"
#include "larp/gpu/draw.h"
#include "larp/gpu/host.h"
#include "larp/gpu/host_list.h"
#include "larp/gpu/root.h"

namespace larp::gpu::rr_view {

namespace {

constexpr std::string_view kModule = "larp_gpu::rrview";

enum class View : u32 {
  Off = 0,
  Depth = 1,
  Motion = 2,
  Colour = 3,
  Hit = 4,
  Guides = 5,
};

constexpr u32 kViewsInTurn = 6;

View view_of(u32 n) noexcept {
  switch (n % kViewsInTurn) {
    case 1: return View::Depth;
    case 2: return View::Motion;
    case 3: return View::Colour;
    case 4: return View::Hit;
    case 5: return View::Guides;
    default: return View::Off;
  }
}

const char* view_name(View v) noexcept {
  switch (v) {
    case View::Off: return "off (the picture as DLSS made it)";
    case View::Depth: return "depth (near red, yellow, green, cyan, far blue; sky black)";
    case View::Motion: return "motion vectors (hue: direction, saturation: length; grey: none)";
    case View::Colour: return "input colour (what DLSS gets, nearest pixel)";
    case View::Hit: return "hit distance (C++ module's copy; near red, far blue, 0 black, negative magenta)";
    case View::Guides:
      return "Ray Reconstruction guides (C++ module's tiles: albedo, specular, normals / roughness, hit distance, "
             "reactive)";
  }
  return "off";
}

std::optional<View> parse_view(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
  std::string lower(value);
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  if (lower.empty() || lower == "0" || lower == "off") return View::Off;
  if (lower == "depth" || lower == "1") return View::Depth;
  if (lower == "motion" || lower == "mv" || lower == "vectors" || lower == "2") return View::Motion;
  if (lower == "colour" || lower == "color" || lower == "input" || lower == "3") return View::Colour;
  if (lower == "hit" || lower == "hitdistance" || lower == "4") return View::Hit;
  if (lower == "guides" || lower == "5") return View::Guides;
  return std::nullopt;
}

std::atomic<u32> g_view{0xFFFF'FFFFu};
std::atomic<bool> g_given_up{false};

void give_up(const std::string& why) {
  if (!g_given_up.exchange(true, std::memory_order_acq_rel)) {
    log_text(Level::Warn, kModule,
             std::format("DLSS view: given up for the run, the picture stays as DLSS made it: {}", why));
  }
}

View current_view() {
  const u32 now = g_view.load(std::memory_order_relaxed);
  if (now != 0xFFFF'FFFFu) return view_of(now);
  const char* asked = std::getenv("LARP_NEO_DLSS_VIEW");
  View first = View::Off;
  if (asked != nullptr) {
    if (const auto parsed = parse_view(asked)) {
      first = *parsed;
    } else {
      log_text(Level::Warn, kModule,
               std::format("DLSS view: LARP_NEO_DLSS_VIEW={} is none of off, depth, motion, colour: off", asked));
    }
  }
  u32 expected = 0xFFFF'FFFFu;
  if (g_view.compare_exchange_strong(expected, static_cast<u32>(first), std::memory_order_relaxed)) {
    log_text(Level::Info, kModule, std::format("DLSS view: {} (F11 steps through the views)", view_name(first)));
  }
  return view_of(g_view.load(std::memory_order_relaxed));
}

void poll_key() {
  static const auto start = std::chrono::steady_clock::now();
  static std::atomic<u64> last_ms{0};
  static std::atomic<u32> was_down{0};
  const u64 now = static_cast<u64>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)
                          .count()) +
                  1;
  const u64 prev = last_ms.load(std::memory_order_relaxed);
  if (prev != 0 && now - prev < 50) return;
  last_ms.store(now, std::memory_order_relaxed);
  DWORD pid = 0;
  const HWND fg = GetForegroundWindow();
  const bool ours = fg != nullptr && GetWindowThreadProcessId(fg, &pid) != 0 && pid == GetCurrentProcessId();
  const bool down = ours && ((static_cast<u16>(GetAsyncKeyState(VK_F11)) & 0x8000u) != 0);
  if (was_down.exchange(down ? 1u : 0u, std::memory_order_relaxed) == 0 && down) {
    const View next = view_of(static_cast<u32>(current_view()) + 1);
    g_view.store(static_cast<u32>(next), std::memory_order_relaxed);
    log_text(Level::Info, kModule, std::format("DLSS view: {} (F11 for the next)", view_name(next)));
  }
}

struct Constants {
  u32 view;
  u32 inverted;
  u32 render[2];
  u32 size[2];
  f32 near_plane;
  f32 far_plane;
  f32 vectors_scale[2];
  f32 vectors_px;
  f32 gain;
};
static_assert(sizeof(Constants) == 48);
constexpr u32 kConstants = sizeof(Constants) / 4;

constexpr const char* kSource = R"HLSL(
cbuffer View : register(b0) {
    uint view;
    uint inverted;
    uint2 render;
    uint2 size;
    float near_plane;
    float far_plane;
    float2 vectors_scale;
    float vectors_px;
    float gain;
};
Texture2D<float4> depth_in : register(t0);
Texture2D<float4> vectors_in : register(t1);
Texture2D<float4> colour_in : register(t2);
RWTexture2D<float4> output : register(u0);
RWTexture2D<float4> hit_in : register(u1);

float3 hue(float h) {
    return saturate(abs(frac(h + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= size.x || id.y >= size.y) return;
    uint2 at = min(uint2((float2(id.xy) + 0.5) * float2(render) / float2(size)), render - 1);
    if (view == 3) {
        output[id.xy] = float4(colour_in.Load(int3(at, 0)).rgb, 1.0);
        return;
    }
    if (view == 5) {
        uint w, h;
        hit_in.GetDimensions(w, h);
        output[id.xy] = float4(hit_in[min(at, uint2(w, h) - 1)].rgb * gain, 1.0);
        return;
    }
    if (view == 4) {
        uint w, h;
        hit_in.GetDimensions(w, h);
        float v = hit_in[min(at / 2, uint2(w, h) - 1)].x;
        float3 hc;
        if (!(abs(v) <= 3.0e38)) hc = (1.0).xxx;
        else if (v == 0.0) hc = (0.0).xxx;
        else if (v < 0.0) hc = float3(1.0, 0.0, 1.0);
        else hc = hue(saturate((log2(v) + 6.64) / 16.6) * 0.66);
        output[id.xy] = float4(hc * gain, 1.0);
        return;
    }
    float3 c;
    if (view == 1) {
        float d = depth_in.Load(int3(at, 0)).r;
        float ds = inverted != 0 ? 1.0 - d : d;
        float t;
        if (ds >= 0.999999) {
            t = -1.0;
        } else if (near_plane > 0.0 && far_plane > near_plane) {
            float z = near_plane * far_plane / (far_plane - ds * (far_plane - near_plane));
            t = saturate(log2(max(z, near_plane) / near_plane) / log2(far_plane / near_plane));
        } else {
            t = 1.0 - pow(saturate(1.0 - ds), 0.1);
        }
        c = t < 0.0 ? (0.0).xxx : hue(t * 0.66);
    } else {
        float2 v = vectors_in.Load(int3(at, 0)).rg * vectors_scale;
        float len = length(v);
        if (len < 1e-3) {
            c = (0.5).xxx;
        } else {
            c = lerp((1.0).xxx, hue(atan2(v.y, v.x) / 6.2831853 + 0.5), saturate(len / vectors_px));
        }
    }
    output[id.xy] = float4(c * gain, 1.0);
}
)HLSL";

constexpr u32 kViews = 320;
constexpr u32 kPerPass = 5;

struct Pass {
  ID3D12DescriptorHeap* views = nullptr;
  usize cpu = 0;
  u64 gpu = 0;
  u32 step = 0;
  mutable std::atomic<u32> next{0};
  ID3D12RootSignature* root = nullptr;
  ID3D12PipelineState* pipeline = nullptr;
};

using CompileFn = HRESULT(WINAPI*)(const void*, SIZE_T, const char*, const void*, void*, const char*, const char*,
                                   UINT, UINT, ID3DBlob**, ID3DBlob**);

const Pass* get_pass(ID3D12Device* device) {
  static std::once_flag once;
  static std::unique_ptr<Pass> pass;
  std::call_once(once, [device] {
    HMODULE mod = LoadLibraryW(L"d3dcompiler_47.dll");
    const auto d3d_compile =
        mod != nullptr ? reinterpret_cast<CompileFn>(reinterpret_cast<void*>(GetProcAddress(mod, "D3DCompile")))
                       : nullptr;
    if (d3d_compile == nullptr) {
      give_up("d3dcompiler_47.dll not found");
      return;
    }
    ID3DBlob* code = nullptr;
    ID3DBlob* errs = nullptr;
    const HRESULT cr =
        d3d_compile(kSource, std::strlen(kSource), "rrview", nullptr, nullptr, "main", "cs_5_1", 0, 0, &code, &errs);
    if (FAILED(cr) || code == nullptr) {
      std::string msg = std::format("shader compile failed ({:#x})", static_cast<u32>(cr));
      if (errs != nullptr) {
        msg += ": ";
        msg.append(static_cast<const char*>(errs->GetBufferPointer()), errs->GetBufferSize());
        errs->Release();
      }
      if (code != nullptr) code->Release();
      give_up(msg);
      return;
    }
    if (errs != nullptr) errs->Release();

    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 3;
    ranges[0].BaseShaderRegister = 0;
    ranges[0].RegisterSpace = 0;
    ranges[0].OffsetInDescriptorsFromTableStart = 0;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = 2;
    ranges[1].BaseShaderRegister = 0;
    ranges[1].RegisterSpace = 0;
    ranges[1].OffsetInDescriptorsFromTableStart = 3;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = D3D12_ROOT_CONSTANTS{0, 0, kConstants};
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = D3D12_ROOT_DESCRIPTOR_TABLE{2, ranges};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rs_desc{};
    rs_desc.NumParameters = 2;
    rs_desc.pParameters = params;
    rs_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ID3DBlob* rs_blob = nullptr;
    HRESULT hr = root::serialize(reinterpret_cast<const root::Desc*>(&rs_desc), D3D_ROOT_SIGNATURE_VERSION_1,
                                 reinterpret_cast<void**>(&rs_blob), nullptr);
    if (FAILED(hr) || rs_blob == nullptr) {
      code->Release();
      if (rs_blob != nullptr) rs_blob->Release();
      give_up(std::format("serialize root signature ({:#x})", static_cast<u32>(hr)));
      return;
    }
    ID3D12RootSignature* root_sig = nullptr;
    hr = device->CreateRootSignature(0, rs_blob->GetBufferPointer(), rs_blob->GetBufferSize(), IID_PPV_ARGS(&root_sig));
    rs_blob->Release();
    if (FAILED(hr) || root_sig == nullptr) {
      code->Release();
      give_up(std::format("create root signature ({:#x})", static_cast<u32>(hr)));
      return;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
    pso_desc.pRootSignature = root_sig;
    pso_desc.CS = D3D12_SHADER_BYTECODE{code->GetBufferPointer(), code->GetBufferSize()};
    ID3D12PipelineState* pso = nullptr;
    hr = device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&pso));
    code->Release();
    if (FAILED(hr) || pso == nullptr) {
      root_sig->Release();
      give_up(std::format("create compute pipeline ({:#x})", static_cast<u32>(hr)));
      return;
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_desc.NumDescriptors = kViews;
    heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ID3D12DescriptorHeap* heap = nullptr;
    hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap));
    if (FAILED(hr) || heap == nullptr) {
      pso->Release();
      root_sig->Release();
      give_up(std::format("create descriptor heap ({:#x})", static_cast<u32>(hr)));
      return;
    }

    auto made = std::make_unique<Pass>();
    made->views = heap;
    made->cpu = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    made->gpu = heap->GetGPUDescriptorHandleForHeapStart().ptr;
    made->step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    made->root = root_sig;
    made->pipeline = pso;
    pass = std::move(made);
  });
  return pass.get();
}

std::optional<DXGI_FORMAT> typed(DXGI_FORMAT format) noexcept {
  switch (format) {
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R32G32_TYPELESS: return DXGI_FORMAT_R32G32_FLOAT;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R8G8_TYPELESS: return DXGI_FORMAT_R8G8_UNORM;
    case DXGI_FORMAT_R8_TYPELESS: return DXGI_FORMAT_R8_UNORM;
    case DXGI_FORMAT_R32G32B32_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return std::nullopt;
    default: return format;
  }
}

f32 env_f32(const char* name, f32 fallback) noexcept {
  const char* v = std::getenv(name);
  if (v == nullptr) return fallback;
  char* end = nullptr;
  const f32 f = std::strtof(v, &end);
  if (end != v && std::isfinite(f) && f > 0.0f) return f;
  return fallback;
}

}  // namespace

bool guides_shown() noexcept { return g_view.load(std::memory_order_relaxed) == static_cast<u32>(View::Guides); }

void record(const list::HostList* list, list::RecordState* state, const Inputs& inputs) {
  poll_key();
  const View v = current_view();
  if (v == View::Off || g_given_up.load(std::memory_order_acquire)) return;
  void* const hit = (v == View::Guides) ? rr_bridge::guides_view() : rr_bridge::hit_view();
  if ((v == View::Hit || v == View::Guides) && hit == nullptr) return;
  if (list == nullptr || list->list == nullptr || inputs.colour == nullptr || inputs.depth == nullptr ||
      inputs.vectors == nullptr || inputs.output == nullptr) {
    return;
  }
  host::Host* h = host::host();
  if (h == nullptr || h->device == nullptr) return;
  const Pass* p = get_pass(h->device);
  if (p == nullptr) return;

  auto* const colour = static_cast<ID3D12Resource*>(inputs.colour);
  auto* const depth = static_cast<ID3D12Resource*>(inputs.depth);
  auto* const vectors = static_cast<ID3D12Resource*>(inputs.vectors);
  auto* const output = static_cast<ID3D12Resource*>(inputs.output);

  const D3D12_RESOURCE_DESC descs[4] = {colour->GetDesc(), depth->GetDesc(), vectors->GetDesc(), output->GetDesc()};
  DXGI_FORMAT formats[4]{};
  for (usize i = 0; i < 4; ++i) {
    const auto f = typed(descs[i].Format);
    if (!f) {
      give_up(std::format("no shader view for format {} (texture {} of colour, depth, vectors, output)",
                          static_cast<u32>(descs[i].Format), i));
      return;
    }
    formats[i] = *f;
  }

  static std::once_flag first_log;
  std::call_once(first_log, [&] {
    log_text(Level::Info, kModule,
             std::format("DLSS view: the first pass; formats colour={} depth={} vectors={} output={}",
                         static_cast<u32>(descs[0].Format), static_cast<u32>(descs[1].Format),
                         static_cast<u32>(descs[2].Format), static_cast<u32>(descs[3].Format)));
  });

  const u32 size[2] = {static_cast<u32>(descs[3].Width), descs[3].Height};
  const f32 near_p = std::min(inputs.planes[0], inputs.planes[1]);
  const f32 far_p = std::max(inputs.planes[0], inputs.planes[1]);
  const auto fix_scale = [](f32 s) { return s == 0.0f ? 1.0f : s; };

  const Constants c{
      .view = static_cast<u32>(v),
      .inverted = inputs.depth_inverted ? 1u : 0u,
      .render = {std::max(inputs.render[0], 1u), std::max(inputs.render[1], 1u)},
      .size = {size[0], size[1]},
      .near_plane = std::isfinite(near_p) ? near_p : 0.0f,
      .far_plane = std::isfinite(far_p) ? far_p : 0.0f,
      .vectors_scale = {fix_scale(inputs.vectors_scale[0]), fix_scale(inputs.vectors_scale[1])},
      .vectors_px = env_f32("LARP_NEO_DLSS_VIEW_MV_PX", 16.0f),
      .gain = env_f32("LARP_NEO_DLSS_VIEW_GAIN", 1.0f),
  };

  const u32 slot = (p->next.fetch_add(1, std::memory_order_relaxed) % (kViews / kPerPass)) * kPerPass;
  const auto cpu = [&](u32 at) -> D3D12_CPU_DESCRIPTOR_HANDLE {
    return D3D12_CPU_DESCRIPTOR_HANDLE{p->cpu + static_cast<usize>(slot + at) * static_cast<usize>(p->step)};
  };

  const auto make_srv = [](DXGI_FORMAT fmt) {
    D3D12_SHADER_RESOURCE_VIEW_DESC d{};
    d.Format = fmt;
    d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Texture2D.MipLevels = 1;
    return d;
  };
  D3D12_UNORDERED_ACCESS_VIEW_DESC write{};
  write.Format = formats[3];
  write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

  cardzones::own(*list, "layer: Neo RR debug view of DLSS's inputs");
  const auto srv_depth = make_srv(formats[1]);
  const auto srv_vectors = make_srv(formats[2]);
  const auto srv_colour = make_srv(formats[0]);
  h->device->CreateShaderResourceView(depth, &srv_depth, cpu(0));
  h->device->CreateShaderResourceView(vectors, &srv_vectors, cpu(1));
  h->device->CreateShaderResourceView(colour, &srv_colour, cpu(2));
  h->device->CreateUnorderedAccessView(output, nullptr, &write, cpu(3));

  auto* const hit_res = static_cast<ID3D12Resource*>(hit);
  D3D12_UNORDERED_ACCESS_VIEW_DESC hit_write = write;
  hit_write.Format = hit_res != nullptr ? hit_res->GetDesc().Format : DXGI_FORMAT_R32_FLOAT;
  h->device->CreateUnorderedAccessView(hit_res, nullptr, &hit_write, cpu(4));

  D3D12_RESOURCE_BARRIER uav_barrier{};
  uav_barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
  list->list->ResourceBarrier(1, &uav_barrier);

  ID3D12DescriptorHeap* heaps[1] = {p->views};
  list->list->SetDescriptorHeaps(1, heaps);
  list->list->SetComputeRootSignature(p->root);
  list->list->SetPipelineState(p->pipeline);
  list->list->SetComputeRoot32BitConstants(0, kConstants, &c, 0);
  list->list->SetComputeRootDescriptorTable(
      1, D3D12_GPU_DESCRIPTOR_HANDLE{p->gpu + static_cast<u64>(slot) * static_cast<u64>(p->step)});
  list->list->Dispatch((size[0] + 7u) / 8u, (size[1] + 7u) / 8u, 1);

  if (state != nullptr) reinterpret_cast<draw::State*>(state)->after_foreign(list);
}

}  // namespace larp::gpu::rr_view
