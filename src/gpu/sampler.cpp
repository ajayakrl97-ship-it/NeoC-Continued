#include "larp/gpu/sampler.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <d3d12.h>
#endif

#include "larp/core/log.h"

namespace larp::gpu::sampler {

#if defined(_WIN32)
static_assert(sizeof(HostDesc) == sizeof(D3D12_SAMPLER_DESC));
static_assert(offsetof(HostDesc, filter) == offsetof(D3D12_SAMPLER_DESC, Filter));
static_assert(offsetof(HostDesc, address_w) == offsetof(D3D12_SAMPLER_DESC, AddressW));
static_assert(offsetof(HostDesc, max_anisotropy) == offsetof(D3D12_SAMPLER_DESC, MaxAnisotropy));
static_assert(offsetof(HostDesc, border_color) == offsetof(D3D12_SAMPLER_DESC, BorderColor));
static_assert(offsetof(HostDesc, max_lod) == offsetof(D3D12_SAMPLER_DESC, MaxLOD));
#endif

namespace {

constexpr std::string_view kModule = "larp_gpu::sampler";
constexpr f32 kMipLodBiasMin = -16.0f;
constexpr f32 kMipLodBiasMax = 15.99f;
constexpr f32 kFloat32Max = 3.402823466e+38f;

std::string_view trim_ascii(std::string_view s) noexcept {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
    s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
    s.remove_suffix(1);
  return s;
}

bool eq_icase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (usize i = 0; i < a.size(); ++i) {
    const unsigned char ca = static_cast<unsigned char>(a[i]);
    const unsigned char cb = static_cast<unsigned char>(b[i]);
    const unsigned char la = (ca >= 'A' && ca <= 'Z') ? static_cast<unsigned char>(ca + ('a' - 'A')) : ca;
    const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<unsigned char>(cb + ('a' - 'A')) : cb;
    if (la != lb) return false;
  }
  return true;
}

bool secondary_bias_on() noexcept {
  static const bool on = [] {
    const char* raw = std::getenv("LARP_SECONDARY_BIAS");
    bool off = false;
    if (raw != nullptr) {
      const std::string_view t = trim_ascii(raw);
      off = eq_icase(t, "0") || eq_icase(t, "off") || eq_icase(t, "false") || eq_icase(t, "no");
    }
    log_text(Level::Info, kModule,
             std::format("samplers: the title's secondary level bias (its upscaler's) is taken "
                         "(LARP_SECONDARY_BIAS=0 leaves it out) on={}",
                         !off ? "true" : "false"));
    return !off;
  }();
  return on;
}

void note_bias(f32 first, f32 second, f32 bias) noexcept {
  static std::mutex mu;
  static std::vector<std::pair<u32, u32>> seen;
  const std::pair<u32, u32> key{std::bit_cast<u32>(first), std::bit_cast<u32>(second)};
  std::lock_guard lock(mu);
  if (seen.size() < 16 && std::ranges::find(seen, key) == seen.end()) {
    seen.push_back(key);
    log_text(Level::Info, kModule,
             std::format("samplers: the title's level bias (its upscaler's is the second) first={} second={} host={}",
                         first, second, bias));
  }
}

f32 level_bias(f32 first, f32 second) noexcept {
  const auto num = [](f32 v) noexcept { return std::isfinite(v) ? v : 0.0f; };
  const f32 sec = std::clamp(num(second), -2.0f, 31.0f / 16.0f);
  return std::clamp(num(first) + sec, kMipLodBiasMin, kMipLodBiasMax);
}

f32 title_bias(const std::array<u32, 27>& words) noexcept {
  const f32 first = std::bit_cast<f32>(words[11]);
  const f32 second = secondary_bias_on() ? std::bit_cast<f32>(words[12]) : 0.0f;
  const f32 bias = level_bias(first, second);
  note_bias(first, second, bias);
  return bias;
}

std::optional<u32> anisotropy_floor() noexcept {
  static const std::optional<u32> floor = []() -> std::optional<u32> {
    const char* raw = std::getenv("LARP_ANISOTROPY");
    if (raw == nullptr) return std::nullopt;
    std::string_view t = trim_ascii(raw);
    while (!t.empty() && (t.back() == 'x' || t.back() == 'X')) t.remove_suffix(1);
    u32 n = 0;
    const auto res = std::from_chars(t.data(), t.data() + t.size(), n);
    if (res.ec == std::errc{} && res.ptr == t.data() + t.size() && n >= 2 && n <= 16) {
      log_text(Level::Info, kModule,
               std::format("samplers: anisotropic ones filter at {}x at least (LARP_ANISOTROPY)", n));
      return n;
    }
    return std::nullopt;
  }();
  return floor;
}

u32 raised(u32 level, bool anisotropic, std::optional<u32> floor) noexcept {
  if (floor && anisotropic && level > 1) return std::min<u32>(std::max<u32>(level, *floor), 16);
  return level;
}

i32 address_mode(u32 mode) noexcept {
  return (mode >= 1 && mode <= 5) ? static_cast<i32>(mode) : 3;  // D3D12_TEXTURE_ADDRESS_MODE_CLAMP = 3
}

i32 comparison_func(u32 func) noexcept {
  return (func >= 1 && func <= 8) ? static_cast<i32>(func) : 1;  // D3D12_COMPARISON_FUNC_NEVER = 1
}

f32 finite_lod(f32 value, f32 fallback) noexcept {
  if (std::isnan(value)) return fallback;
  return std::clamp(value, -kFloat32Max, kFloat32Max);
}

f32 border_component(f32 value) noexcept {
  if (std::isnan(value)) return 0.0f;
  return std::clamp(value, 0.0f, 1.0f);
}

// The fields both forms share.
struct Fields {
  // Point 0, bilinear 1, anisotropic point 2, anisotropic bilinear 3.
  u32 mag, min;
  // None 0, point 1, linear 2.
  u32 mip;
  // Plain 0, minimum 1, maximum 2.
  u32 mode;
  // Host address modes.
  u32 address[3];
  u32 anisotropy;
  // Host comparison function.
  u32 compare;
  f32 min_lod, max_lod, bias;
  f32 border[4];

  [[nodiscard]] HostDesc host(bool allow_aniso_point_mip) const noexcept {
    const auto linear = [](u32 f) { return u32{f == 1 || f == 3}; };
    const bool aniso = mag >= 2 || min >= 2;
    // The console compares when the instruction says so, with the sampler's
    // function; the host needs a comparison sampler for that. A sampler given
    // a real test (less ... greater-or-equal) is one; never, always and none
    // are plain samplers.
    constexpr u32 kLess = 2, kGreaterEqual = 7;
    const bool compares = compare >= kLess && compare <= kGreaterEqual;
    const u32 reduction = mode == 1 ? 2 : mode == 2 ? 3 : u32{compares};
    // #6531: anisotropic with point mips (0x54) where supported by D3D12_OPTIONS19, else 0x55.
    const u32 filter = aniso ? (0x54u | u32{mip == 2 || !allow_aniso_point_mip})
                             : (linear(min) << 4 | linear(mag) << 2 | u32{mip == 2});
    const f32 min_l = finite_lod(min_lod, 0.0f);
    const f32 max_l = mip == 0 ? min_l : std::max(finite_lod(max_lod, min_l), min_l);
    HostDesc d{};
    d.filter = static_cast<i32>(reduction << 7 | filter);
    d.address_u = address_mode(address[0]);
    d.address_v = address_mode(address[1]);
    d.address_w = address_mode(address[2]);
    d.mip_lod_bias = std::isnan(bias) ? 0.0f : std::clamp(bias, kMipLodBiasMin, kMipLodBiasMax);
    d.max_anisotropy = aniso ? std::clamp<u32>(raised(anisotropy, true, anisotropy_floor()), 1, 16) : 1;
    d.comparison_func = reduction == 1 ? comparison_func(compare) : 1;
    for (usize i = 0; i < 4; ++i) d.border_color[i] = border_component(border[i]);
    d.min_lod = min_l;
    d.max_lod = max_l;
    return d;
  }
};

}  // namespace

bool aniso_point_mip(ID3D12Device* device) noexcept {
#if defined(_WIN32)
  if (device == nullptr) return false;
  static const bool supported = [device] {
    D3D12_FEATURE_DATA_D3D12_OPTIONS19 options{};
    return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS19, &options, sizeof options)) &&
           options.AnisoFilterWithPointMipSupported != FALSE;
  }();
  return supported;
#else
  (void)device;
  return false;
#endif
}

HostDesc console(const std::array<u32, 27>& w, bool allow_aniso_point_mip) noexcept {
  const auto f = [&](usize i) { return std::bit_cast<f32>(w[i]); };
  Fields x{};
  x.mag = w[1];
  x.min = w[2];
  x.mip = w[3];
  x.mode = w[5];
  x.address[0] = w[6];
  x.address[1] = w[7];
  x.address[2] = w[8];
  x.min_lod = f(9);
  x.max_lod = f(10);
  x.bias = title_bias(w);
  x.anisotropy = w[13];
  x.compare = w[16];
  for (usize i = 0; i < 4; ++i) x.border[i] = f(17 + i);
  return x.host(allow_aniso_point_mip);
}

}  // namespace larp::gpu::sampler
