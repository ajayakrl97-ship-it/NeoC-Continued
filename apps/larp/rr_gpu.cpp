// The Neo RR project's C++ Ray Reconstruction module: its own D3D12 compute passes (rr_gpu.h).
#include "rr_gpu.h"

#if defined(_WIN32)

#include <d3dcompiler.h>
#include <windows.h>

#include <format>

namespace larp::app::rr_gpu {
namespace {

std::string hr_text(HRESULT hr) { return std::format("HRESULT {:#010x}", static_cast<uint32_t>(hr)); }

template <class T>
void release(T*& p) {
  if (p != nullptr) p->Release();
  p = nullptr;
}

// An export as a function pointer of the type it has.
template <class F>
F exported(HMODULE m, const char* name) {
  return m != nullptr ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
}

pD3DCompile compiler(std::string* why) {
  static const pD3DCompile fn = exported<pD3DCompile>(LoadLibraryW(L"d3dcompiler_47.dll"), "D3DCompile");
  if (fn == nullptr) *why = "d3dcompiler_47.dll or its D3DCompile not found";
  return fn;
}

// `D3D12SerializeRootSignature` (d3d12.h).
using Serialize = HRESULT(WINAPI*)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**,
                                   ID3DBlob**);

Serialize serializer(std::string* why) {
  static const Serialize fn = [] {
    HMODULE m = GetModuleHandleW(L"d3d12.dll");
    if (m == nullptr) m = LoadLibraryW(L"d3d12.dll");
    return exported<Serialize>(m, "D3D12SerializeRootSignature");
  }();
  if (fn == nullptr) *why = "d3d12.dll's D3D12SerializeRootSignature not found";
  return fn;
}

std::string blob_text(ID3DBlob* blob) {
  if (blob == nullptr) return {};
  return std::string(static_cast<const char*>(blob->GetBufferPointer()), blob->GetBufferSize());
}

}  // namespace

DXGI_FORMAT typed(DXGI_FORMAT format) {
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
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_UNKNOWN;
    default: return format;
  }
}

bool Pass::make(ID3D12Device* device, const std::string& hlsl, uint32_t srvs, uint32_t uavs, uint32_t constants,
                std::string* why) {
  device_ = device;
  srvs_ = srvs;
  uavs_ = uavs;
  constants_ = constants;
  const pD3DCompile compile = compiler(why);
  const Serialize serialize = serializer(why);
  if (compile == nullptr || serialize == nullptr) return false;

  D3D12_DESCRIPTOR_RANGE ranges[2] = {};
  UINT range_count = 0;
  if (srvs != 0) ranges[range_count++] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, srvs, 0, 0, 0};
  if (uavs != 0) ranges[range_count++] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, uavs, 0, 0, srvs};
  D3D12_ROOT_PARAMETER params[2] = {};
  UINT param_count = 0;
  D3D12_ROOT_PARAMETER& table = params[param_count++];
  table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
  table.DescriptorTable = {range_count, ranges};
  table.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  if (constants != 0) {
    D3D12_ROOT_PARAMETER& c = params[param_count++];
    c.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    c.Constants = {0, 0, constants};
    c.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  }
  const D3D12_ROOT_SIGNATURE_DESC desc = {param_count, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
  ID3DBlob* blob = nullptr;
  ID3DBlob* errors = nullptr;
  HRESULT hr = serialize(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
  if (FAILED(hr)) {
    *why = std::format("root signature: {} {}", hr_text(hr), blob_text(errors));
    release(errors);
    return false;
  }
  hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_));
  release(blob);
  if (FAILED(hr)) {
    *why = std::format("CreateRootSignature: {}", hr_text(hr));
    return false;
  }

  ID3DBlob* code = nullptr;
  hr = compile(hlsl.data(), hlsl.size(), "neo-rr", nullptr, nullptr, "main", "cs_5_1", 0, 0, &code, &errors);
  if (FAILED(hr)) {
    *why = std::format("shader: {} {}", hr_text(hr), blob_text(errors));
    release(errors);
    return false;
  }
  release(errors);
  D3D12_COMPUTE_PIPELINE_STATE_DESC pso = {};
  pso.pRootSignature = root_;
  pso.CS = {code->GetBufferPointer(), code->GetBufferSize()};
  hr = device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&pipeline_));
  release(code);
  if (FAILED(hr)) {
    *why = std::format("CreateComputePipelineState: {}", hr_text(hr));
    return false;
  }

  D3D12_DESCRIPTOR_HEAP_DESC heap = {};
  heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  heap.NumDescriptors = kRing * (srvs + uavs);
  heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  hr = device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&heap_));
  if (FAILED(hr)) {
    *why = std::format("CreateDescriptorHeap: {}", hr_text(hr));
    release(pipeline_);
    return false;
  }
  cpu_ = heap_->GetCPUDescriptorHandleForHeapStart();
  gpu_ = heap_->GetGPUDescriptorHandleForHeapStart();
  step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  return true;
}

void Pass::record(ID3D12GraphicsCommandList* list, std::span<const View> srvs, std::span<const View> uavs,
                  const void* constants, uint32_t groups_x, uint32_t groups_y) {
  if (!made()) return;
  const uint32_t per = srvs_ + uavs_;
  const uint32_t first = (next_.fetch_add(1, std::memory_order_relaxed) % kRing) * per;
  const auto cpu = [&](uint32_t i) { return D3D12_CPU_DESCRIPTOR_HANDLE{cpu_.ptr + SIZE_T{first + i} * step_}; };
  for (uint32_t i = 0; i < srvs_; ++i) {
    const View v = i < srvs.size() ? srvs[i] : View{};
    D3D12_SHADER_RESOURCE_VIEW_DESC d = {};
    DXGI_FORMAT f = v.format;
    if (f == DXGI_FORMAT_UNKNOWN && v.texture != nullptr) f = typed(v.texture->GetDesc().Format);
    d.Format = f == DXGI_FORMAT_UNKNOWN ? DXGI_FORMAT_R32_FLOAT : f;
    d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(v.texture, &d, cpu(i));
  }
  for (uint32_t i = 0; i < uavs_; ++i) {
    const View v = i < uavs.size() ? uavs[i] : View{};
    D3D12_UNORDERED_ACCESS_VIEW_DESC d = {};
    DXGI_FORMAT f = v.format;
    if (f == DXGI_FORMAT_UNKNOWN && v.texture != nullptr) f = typed(v.texture->GetDesc().Format);
    d.Format = f == DXGI_FORMAT_UNKNOWN ? DXGI_FORMAT_R32_FLOAT : f;
    d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device_->CreateUnorderedAccessView(v.texture, nullptr, &d, cpu(srvs_ + i));
  }
  ID3D12DescriptorHeap* heaps[] = {heap_};
  list->SetDescriptorHeaps(1, heaps);
  list->SetComputeRootSignature(root_);
  list->SetPipelineState(pipeline_);
  list->SetComputeRootDescriptorTable(0, D3D12_GPU_DESCRIPTOR_HANDLE{gpu_.ptr + UINT64{first} * step_});
  if (constants_ != 0 && constants != nullptr) list->SetComputeRoot32BitConstants(1, constants_, constants, 0);
  list->Dispatch(groups_x, groups_y, 1);
  D3D12_RESOURCE_BARRIER barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
  list->ResourceBarrier(1, &barrier);
}

ID3D12Resource* make_texture(ID3D12Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format,
                             const wchar_t* name, std::string* why) {
  D3D12_HEAP_PROPERTIES heap = {};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC desc = {};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = width;
  desc.Height = height;
  desc.DepthOrArraySize = 1;
  desc.MipLevels = 1;
  desc.Format = format;
  desc.SampleDesc.Count = 1;
  desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  ID3D12Resource* texture = nullptr;
  const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                     IID_PPV_ARGS(&texture));
  if (FAILED(hr)) {
    *why = std::format("CreateCommittedResource {}x{} format {}: {}", width, height, static_cast<int>(format),
                       hr_text(hr));
    return nullptr;
  }
  if (name != nullptr) texture->SetName(name);
  return texture;
}

}  // namespace larp::app::rr_gpu

#endif  // _WIN32
