// mfg.rs on the machine: the adapters by DXGI, the process's modules and the
// patch of the Ada gate.
#include "larp/gpu/mfg.h"

#include <windows.h>
#include <dxgi1_6.h>
#include <psapi.h>

#include <atomic>
#include <format>
#include <string>
#include <vector>

#include "env_win.h"
#include "larp/core/log.h"

namespace larp::gpu::mfg {

namespace {

constexpr std::string_view kModule = "larp_gpu::mfg";
constexpr u8 kArchUnset = 0xff;

std::atomic<u8> g_arch{kArchUnset};
std::atomic<bool> g_external_loaded{false};
std::atomic<bool> g_gate_patched{false};
std::atomic<bool> g_gate_missing{false};
std::atomic<bool> g_gate_rejected{false};
std::atomic<u32> g_gate_max_generated{5};

std::optional<Arch> arch_from(u8 v) noexcept {
  return v <= static_cast<u8>(Arch::Other) ? std::optional(static_cast<Arch>(v)) : std::nullopt;
}

// String::from_utf16_lossy.
std::string utf8_lossy(const wchar_t* text, usize len) {
  if (len == 0) return {};
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
  if (bytes <= 0) return {};
  std::string out(static_cast<usize>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(len), out.data(), bytes, nullptr, nullptr);
  return out;
}

std::string description_of(const DXGI_ADAPTER_DESC1& desc) {
  usize len = 0;
  while (len < std::size(desc.Description) && desc.Description[len] != 0) ++len;
  return utf8_lossy(desc.Description, len);
}

std::optional<Arch> arch_from_desc(const DXGI_ADAPTER_DESC1& desc, u32 skip_flags) {
  if ((desc.Flags & skip_flags) != 0 || desc.VendorId != 0x10DE) return std::nullopt;
  return detail::classify_adapter_description(description_of(desc));
}

template <class T>
struct Com {
  T* p = nullptr;
  Com() = default;
  Com(const Com&) = delete;
  Com& operator=(const Com&) = delete;
  ~Com() {
    if (p != nullptr) p->Release();
  }
};

HMODULE dxgi_module() {
  static const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  return dxgi;
}

bool factory2(REFIID iid, void** out) {
  using Create = HRESULT(WINAPI*)(UINT, REFIID, void**);
  const HMODULE dxgi = dxgi_module();
  if (dxgi == nullptr) return false;
  const auto create = reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory2")));
  return create != nullptr && SUCCEEDED(create(0, iid, out)) && *out != nullptr;
}

bool factory1(REFIID iid, void** out) {
  using Create = HRESULT(WINAPI*)(REFIID, void**);
  const HMODULE dxgi = dxgi_module();
  if (dxgi == nullptr) return false;
  const auto create = reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
  return create != nullptr && SUCCEEDED(create(iid, out)) && *out != nullptr;
}

Arch detect_arch_dxgi() {
  const u32 skip_flags = static_cast<u32>(DXGI_ADAPTER_FLAG_SOFTWARE) | static_cast<u32>(DXGI_ADAPTER_FLAG_REMOTE);
  std::optional<Arch> fallback;

  {
    Com<IDXGIFactory6> factory6;
    if (factory2(IID_PPV_ARGS(&factory6.p))) {
      for (UINT index = 0; index < 32; ++index) {
        Com<IDXGIAdapter1> adapter;
        if (FAILED(factory6.p->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                           IID_PPV_ARGS(&adapter.p))) ||
            adapter.p == nullptr)
          break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter.p->GetDesc1(&desc))) continue;
        if (const auto detected = arch_from_desc(desc, skip_flags)) {
          if (*detected != Arch::Other) return *detected;
          if (!fallback) fallback = *detected;
        }
      }
      if (fallback) return *fallback;
    }
  }

  Com<IDXGIFactory1> factory;
  if (!factory1(IID_PPV_ARGS(&factory.p))) return Arch::Other;
  for (UINT index = 0; index < 32; ++index) {
    Com<IDXGIAdapter1> adapter;
    if (FAILED(factory.p->EnumAdapters1(index, &adapter.p)) || adapter.p == nullptr) break;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter.p->GetDesc1(&desc))) continue;
    if (const auto detected = arch_from_desc(desc, skip_flags)) {
      if (*detected != Arch::Other) return *detected;
      if (!fallback) fallback = *detected;
    }
  }
  return fallback.value_or(Arch::Other);
}

bool range_is_readable(const u8* start, usize len) {
  if (len == 0) return true;
  usize cursor = reinterpret_cast<usize>(start);
  if (cursor > ~usize{0} - len) return false;
  const usize end = cursor + len;
  while (cursor < end) {
    MEMORY_BASIC_INFORMATION mbi{};
    const SIZE_T queried = VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof mbi);
    if (queried == 0 || mbi.State != MEM_COMMIT || !detail::is_readable_protect(mbi.Protect)) return false;
    const usize base = reinterpret_cast<usize>(mbi.BaseAddress);
    const usize region_end = base > ~usize{0} - mbi.RegionSize ? ~usize{0} : base + mbi.RegionSize;
    if (region_end <= cursor) return false;
    cursor = region_end;
  }
  return true;
}

usize saturating_sub(usize a, usize b) noexcept { return a > b ? a - b : 0; }
usize saturating_add(usize a, usize b) noexcept { return a > ~usize{0} - b ? ~usize{0} : a + b; }

struct PatchOutcome {
  enum class Kind : u8 { Patched, AlreadyPatched, GateMissing, Rejected };
  Kind kind = Kind::GateMissing;
  u32 rva = 0;
  u32 max_gen = 0;
  const char* why = nullptr;
};

PatchOutcome rejected(const char* why) { return {PatchOutcome::Kind::Rejected, 0, 0, why}; }

PatchOutcome inspect_and_patch_module(HMODULE module) {
  const u8* const base = reinterpret_cast<const u8*>(module);
  if (base == nullptr) return rejected("null module handle");

  MEMORY_BASIC_INFORMATION hdr_mbi{};
  if (VirtualQuery(base, &hdr_mbi, sizeof hdr_mbi) == 0 || hdr_mbi.State != MEM_COMMIT ||
      !detail::is_readable_protect(hdr_mbi.Protect))
    return rejected("module header is not readable");
  const usize hdr_avail = std::min<usize>(
      saturating_sub(saturating_add(reinterpret_cast<usize>(hdr_mbi.BaseAddress), hdr_mbi.RegionSize),
                     reinterpret_cast<usize>(base)),
      0x10'000);
  if (hdr_avail < 0x100) return rejected("module header region too small");
  const auto layout = detail::parse_pe_layout(std::span<const u8>(base, hdr_avail));
  if (!layout) return rejected("invalid PE64 header");

  std::vector<detail::ExecSlice> sections;
  sections.reserve(layout->exec_sections.size());
  for (const detail::ExecSection& sec : layout->exec_sections) {
    const u8* const sec_ptr = base + sec.rva;
    if (!range_is_readable(sec_ptr, sec.size)) continue;
    sections.push_back({sec.rva, std::span<const u8>(sec_ptr, sec.size)});
  }

  const u32 size_of_image = layout->size_of_image;
  const detail::GateScanResult scan = detail::scan_and_validate_gate(
      sections, size_of_image,
      [&](u32 target_rva) -> std::optional<std::array<u8, 4>> {
        if (target_rva > 0xffff'ffffu - 4 || target_rva + 4 > size_of_image) return std::nullopt;
        const u8* const ptr = base + target_rva;
        if (!range_is_readable(ptr, 4)) return std::nullopt;
        return std::array<u8, 4>{ptr[0], ptr[1], ptr[2], ptr[3]};
      },
      [&](u32 rva, u32 seh_end_rva) {
        const u64 base_u64 = reinterpret_cast<u64>(base);
        DWORD64 img_a = 0;
        DWORD64 img_b = 0;
        const auto* const fn_a = RtlLookupFunctionEntry(base_u64 + rva, &img_a, nullptr);
        const auto* const fn_b = RtlLookupFunctionEntry(base_u64 + seh_end_rva, &img_b, nullptr);
        return fn_a != nullptr && fn_b != nullptr && img_a == base_u64 && img_b == base_u64;
      });

  switch (scan.kind) {
    case detail::GateScanResult::Kind::Found:
      break;
    case detail::GateScanResult::Kind::NotFound:
      return {PatchOutcome::Kind::GateMissing, 0, 0, nullptr};
    case detail::GateScanResult::Kind::Ambiguous:
      return rejected("multiple gate signature matches");
    case detail::GateScanResult::Kind::Invalid:
      return rejected(scan.why);
  }
  const detail::GateCandidate& cand = scan.found;

  u8* const patch_ptr = const_cast<u8*>(base) + cand.patch_rva;

  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(patch_ptr, &mbi, sizeof mbi) == 0 || mbi.State != MEM_COMMIT)
    return rejected("patch page is not committed");
  const usize remaining = saturating_sub(saturating_add(reinterpret_cast<usize>(mbi.BaseAddress), mbi.RegionSize),
                                         reinterpret_cast<usize>(patch_ptr));
  if (remaining < 2) return rejected("patch crosses memory region");

  if (cand.kind == detail::GateKind::AlreadyPatched) {
    const DWORD base_prot = mbi.Protect & 0xFF;
    if ((mbi.Protect & PAGE_GUARD) == 0 &&
        (base_prot == PAGE_EXECUTE_READ || base_prot == PAGE_EXECUTE_WRITECOPY || base_prot == PAGE_EXECUTE_READWRITE))
      return {PatchOutcome::Kind::AlreadyPatched, 0, cand.max_gen, nullptr};
    return rejected("unexpected page protection on already-patched gate");
  }

  if ((mbi.Protect & 0xFF) != PAGE_EXECUTE_READ || (mbi.Protect & PAGE_GUARD) != 0)
    return rejected("gate page is not PAGE_EXECUTE_READ");

  DWORD old_protect = 0;
  if (VirtualProtect(patch_ptr, 2, PAGE_EXECUTE_WRITECOPY, &old_protect) == 0)
    return rejected("VirtualProtect(PAGE_EXECUTE_WRITECOPY) failed");

  const u16 jump = static_cast<u16>(detail::kGatePatchedJmp[0] | (detail::kGatePatchedJmp[1] << 8));
  if (reinterpret_cast<usize>(patch_ptr) % 2 == 0) {
    // One aligned 16-bit store, as the Rust's AtomicU16 (SeqCst).
    InterlockedExchange16(reinterpret_cast<SHORT*>(patch_ptr), static_cast<SHORT>(jump));
  } else {
    std::memcpy(patch_ptr, &jump, sizeof jump);
  }
  FlushInstructionCache(GetCurrentProcess(), patch_ptr, 2);

  DWORD restored = 0;
  VirtualProtect(patch_ptr, 2, old_protect, &restored);

  return {PatchOutcome::Kind::Patched, cand.rva, cand.max_gen, nullptr};
}

}  // namespace

bool enabled() {
  const auto value = env::var(L"LARP_MFG_UNLOCKER");
  return detail::parse_enabled(value ? std::optional<std::string_view>(*value) : std::nullopt);
}

void set_external_loaded(bool loaded) noexcept { g_external_loaded.store(loaded, std::memory_order_release); }
bool external_loaded() noexcept { return g_external_loaded.load(std::memory_order_acquire); }
bool gate_patched() noexcept { return g_gate_patched.load(std::memory_order_acquire); }

void set_device_adapter(u32 luid_low, i32 luid_high) {
  Com<IDXGIAdapter1> adapter;
  {
    Com<IDXGIFactory4> factory4;
    const LUID luid{luid_low, luid_high};
    if (!factory2(IID_PPV_ARGS(&factory4.p)) ||
        FAILED(factory4.p->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter.p))))
      adapter.p = nullptr;
  }
  if (adapter.p == nullptr) {
    Com<IDXGIFactory1> factory;
    if (!factory1(IID_PPV_ARGS(&factory.p))) return;
    for (UINT index = 0; index < 32; ++index) {
      Com<IDXGIAdapter1> each;
      if (FAILED(factory.p->EnumAdapters1(index, &each.p)) || each.p == nullptr) break;
      DXGI_ADAPTER_DESC1 desc{};
      if (SUCCEEDED(each.p->GetDesc1(&desc)) && desc.AdapterLuid.LowPart == luid_low &&
          desc.AdapterLuid.HighPart == luid_high) {
        adapter.p = each.p;
        each.p = nullptr;
        break;
      }
    }
  }
  if (adapter.p == nullptr) return;
  DXGI_ADAPTER_DESC1 desc{};
  if (FAILED(adapter.p->GetDesc1(&desc))) return;
  const Arch detected =
      desc.VendorId == 0x10DE ? detail::classify_adapter_description(description_of(desc)) : Arch::Other;
  g_arch.store(static_cast<u8>(detected), std::memory_order_release);
}

Arch arch() {
  if (const auto cached = arch_from(g_arch.load(std::memory_order_acquire))) return *cached;
  const Arch detected = detect_arch_dxgi();
  u8 unset = kArchUnset;
  g_arch.compare_exchange_strong(unset, static_cast<u8>(detected), std::memory_order_acq_rel, std::memory_order_acquire);
  return arch_from(g_arch.load(std::memory_order_acquire)).value_or(detected);
}

void try_unlock_loaded_providers() {
  if (!enabled() || external_loaded() || arch() != Arch::Ada) return;

  const HANDLE process = GetCurrentProcess();
  std::vector<HMODULE> modules(512, nullptr);
  DWORD needed = 0;
  for (;;) {
    const DWORD cap_bytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
    if (EnumProcessModules(process, modules.data(), cap_bytes, &needed) == 0) return;
    const usize count = needed / sizeof(HMODULE);
    if (count <= modules.size()) {
      modules.resize(count);
      break;
    }
    modules.resize(count, nullptr);
  }

  wchar_t path_buf[1024];
  bool any_patched = false;
  bool any_missing = false;
  bool any_rejected = false;
  std::optional<u32> discovered_max_gen;

  for (const HMODULE module : modules) {
    if (module == nullptr) continue;
    const DWORD len = GetModuleFileNameW(module, path_buf, static_cast<DWORD>(std::size(path_buf)));
    if (len == 0) continue;
    const std::string full_path = utf8_lossy(path_buf, len);
    const usize cut = full_path.find_last_of("\\/");
    const std::string_view file_name =
        cut == std::string::npos ? std::string_view(full_path) : std::string_view(full_path).substr(cut + 1);
    if (!detail::is_dlssg_provider_path(full_path, file_name)) continue;

    const PatchOutcome outcome = inspect_and_patch_module(module);
    switch (outcome.kind) {
      case PatchOutcome::Kind::Patched:
        any_patched = true;
        discovered_max_gen = outcome.max_gen;
        log_text(Level::Info, kModule,
                 std::format("MFG Unlocker: Ada ngx_mfg_gate patched module={} rva={:#x} max_x={}", file_name, outcome.rva,
                             outcome.max_gen + 1));
        break;
      case PatchOutcome::Kind::AlreadyPatched:
        any_patched = true;
        discovered_max_gen = outcome.max_gen;
        log_text(Level::Debug, kModule,
                 std::format("MFG Unlocker: Ada ngx_mfg_gate already patched module={} max_x={}", file_name,
                             outcome.max_gen + 1));
        break;
      case PatchOutcome::Kind::GateMissing:
        any_missing = true;
        log_text(Level::Warn, kModule,
                 std::format("MFG Unlocker: nvngx_dlssg lacks multi-frame gate; holding Ada at 2x module={}", file_name));
        break;
      case PatchOutcome::Kind::Rejected:
        any_rejected = true;
        log_text(Level::Warn, kModule,
                 std::format("MFG Unlocker: Ada ngx_mfg_gate validation rejected patch; holding safe cap module={} "
                             "reason={}",
                             file_name, outcome.why));
        break;
    }
  }

  if (any_patched) {
    if (discovered_max_gen)
      g_gate_max_generated.store(std::clamp<u32>(*discovered_max_gen, 1, 5), std::memory_order_release);
    g_gate_patched.store(true, std::memory_order_release);
    g_gate_missing.store(false, std::memory_order_release);
    g_gate_rejected.store(false, std::memory_order_release);
  } else if (!g_gate_patched.load(std::memory_order_acquire)) {
    if (any_missing) g_gate_missing.store(true, std::memory_order_release);
    if (any_rejected) g_gate_rejected.store(true, std::memory_order_release);
  }
}

u32 effective_max_generated(u32 native_most) {
  return detail::effective_max_generated_with(
      native_most, arch(), enabled(), external_loaded(), g_gate_patched.load(std::memory_order_acquire),
      g_gate_missing.load(std::memory_order_acquire), g_gate_rejected.load(std::memory_order_acquire),
      g_gate_max_generated.load(std::memory_order_acquire));
}

std::optional<std::string> status_note() {
  return detail::status_note_with(arch(), enabled(), external_loaded(), g_gate_patched.load(std::memory_order_acquire),
                                  g_gate_missing.load(std::memory_order_acquire),
                                  g_gate_rejected.load(std::memory_order_acquire),
                                  g_gate_max_generated.load(std::memory_order_acquire));
}

namespace detail {
void set_arch(std::optional<Arch> arch) noexcept {
  g_arch.store(arch ? static_cast<u8>(*arch) : kArchUnset, std::memory_order_release);
}
}  // namespace detail

}  // namespace larp::gpu::mfg
