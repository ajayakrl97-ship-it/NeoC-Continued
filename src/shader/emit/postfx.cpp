// Pure C++ port of crates/larp-shader/src/emit/postfx.rs (Darner post-processing strips, rr/0338).
#include "larp/shader/emit/postfx.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "larp/shader/dxbc.h"
#include "larp/shader/emit/by_hash.h"
#include "larp/shader/emit/emit.h"
#include "larp/shader/gfx10.h"

namespace larp::shader::emit::postfx {

namespace {

thread_local Strips t_strips{};

constexpr u32 kGuard = 0xBF85'0053u;   // s_cbranch_scc1 +83
constexpr u32 kAlways = 0xBF82'0053u;  // s_branch +83
constexpr u32 kNop = 0xBF80'0000u;

bool contains_bytes(std::span<const u8> hay, std::string_view needle) noexcept {
  if (needle.empty() || hay.size() < needle.size()) return false;
  for (usize i = 0; i + needle.size() <= hay.size(); ++i) {
    if (std::memcmp(hay.data() + i, needle.data(), needle.size()) == 0) return true;
  }
  return false;
}

bool writes_vgpr(const gfx10::Instruction& i, u32 r) noexcept {
  if (i.words.empty()) return false;
  const u32 w = i.words[0];
  const u32 w1 = i.words.size() > 1 ? i.words[1] : 0u;
  const auto span = [&](u32 base, u32 n) { return r >= base && r < base + n; };
  if ((w >> 31) == 0) {
    const u32 enc = w >> 25;
    if (enc == 0x3Eu) return false;
    if (enc == 0x3Fu) return ((w >> 9) & 0xFFu) != 2u && ((w >> 17) & 0xFFu) == r;
    return ((w >> 17) & 0xFFu) == r;
  }
  switch (w >> 26) {
    case 0x35u: return ((w >> 16) & 0x3FFu) >= 0x100u && (w & 0xFFu) == r;
    case 0x33u: return (w & 0xFFu) == r;
    case 0x32u: return ((w >> 18) & 0xFFu) == r;
    case 0x3Cu: return span((w1 >> 8) & 0xFFu, std::max<u32>(static_cast<u32>(std::popcount((w >> 8) & 0xFu)), 1u));
    case 0x38u: return span((w1 >> 8) & 0xFFu, 4u);
    case 0x36u:
    case 0x37u: return span(w1 >> 24, 4u);
    default: return false;
  }
}

bool ruled(const NativeProgram& native) noexcept {
  const usize len = native.code.size();
  const u64 fnv = by_hash::code_key(native.code);
  const bool wave32 = host_uses_wave32();
  const bool amd = host_amd();
  for (const by_hash::Code& r : by_hash::codes()) {
    if (r.len == len && r.fnv == fnv && r.enabled_on(wave32, amd)) return true;
  }
  return false;
}

std::optional<std::pair<usize, u32>> vignette_branch(const NativeProgram& native) {
  if (native.stage != HwStage::Ps) return std::nullopt;
  const auto insns = gfx10::decode(native.code);
  if (!insns || insns->size() < 4) return std::nullopt;
  for (usize i = 0; i + 4 <= insns->size(); ++i) {
    const auto& load = (*insns)[i];
    const auto& wait = (*insns)[i + 1];
    const auto& cmp = (*insns)[i + 2];
    const auto& branch = (*insns)[i + 3];
    if (load.name() != "s_buffer_load_dwordx4" || wait.name() != "s_waitcnt" || cmp.name() != "s_cmp_eq_u32" ||
        branch.name() != "s_cbranch_scc1" || branch.words.empty() || branch.words[0] != kGuard) {
      continue;
    }
    const auto lf = gfx10::decode_fields(load, native.wave64);
    const auto* smem = std::get_if<gfx10::fields::Smem>(&lf);
    if (smem == nullptr || !smem->data || smem->data->kind != gfx10::Operand::Scalar || smem->data->dwords != 4 ||
        smem->offset != 544) {
      continue;
    }
    const u8 d = smem->data->code;
    const auto cf = gfx10::decode_fields(cmp, native.wave64);
    const auto* sop = std::get_if<gfx10::fields::Sop>(&cf);
    if (sop == nullptr || sop->src.size() != 2) continue;
    const u8 d3 = static_cast<u8>(std::min<u32>(u32{d} + 3u, 255u));
    if (sop->src[0].kind == gfx10::Operand::Scalar && sop->src[0].code == d3 && sop->src[0].dwords == 1 &&
        sop->src[1].kind == gfx10::Operand::Const && sop->src[1].code == 128) {
      return std::pair<usize, u32>{branch.offset, kAlways};
    }
  }
  return std::nullopt;
}

std::optional<std::array<std::pair<usize, u32>, 6>> find_postfx_gradient_muls(const NativeProgram& native) {
  if (native.stage != HwStage::Ps) return std::nullopt;
  const auto decoded = gfx10::decode(native.code);
  if (!decoded) return std::nullopt;
  const auto& insns = *decoded;
  const auto load16 = [&](const gfx10::Instruction& i, i32 at) {
    if (i.name() != "s_buffer_load_dwordx16") return false;
    const auto f = gfx10::decode_fields(i, native.wave64);
    const auto* smem = std::get_if<gfx10::fields::Smem>(&f);
    return smem != nullptr && smem->data && smem->data->kind == gfx10::Operand::Scalar && smem->data->dwords == 16 &&
           smem->offset == at;
  };
  usize start = insns.size();
  for (usize i = 0; i < insns.size(); ++i) {
    if (load16(insns[i], 0x290)) {
      start = i;
      break;
    }
  }
  if (start == insns.size()) return std::nullopt;
  usize horizontal = insns.size();
  for (usize i = start; i < insns.size(); ++i) {
    if (load16(insns[i], 0x2D0)) {
      horizontal = i;
      break;
    }
  }
  if (horizontal == insns.size()) return std::nullopt;
  usize end = insns.size();
  for (usize i = horizontal; i < insns.size(); ++i) {
    if (insns[i].name() == "s_cbranch_scc1") {
      end = i;
      break;
    }
  }
  if (end == insns.size()) return std::nullopt;

  const auto last_writer = [&](usize k, u32 r) -> std::optional<usize> {
    for (usize j = k; j > start; --j) {
      if (writes_vgpr(insns[j - 1], r)) return j - 1;
    }
    return std::nullopt;
  };
  const auto lerp_on = [&](usize k, u32 r, u32 uv) {
    const auto j = last_writer(k, r);
    return j && insns[*j].words.size() == 1 && (insns[*j].words[0] >> 25) == 0x2Bu &&
           ((insns[*j].words[0] >> 9) & 0xFFu) == uv;
  };
  const auto mul = [](const gfx10::Instruction& i) -> std::optional<std::tuple<u32, u32, u32>> {
    if (i.words.size() != 1 || i.name() != "v_mul_legacy_f32") return std::nullopt;
    const u32 w = i.words[0];
    const u32 src0 = w & 0x1FFu;
    if ((w >> 25) == 0x07u && src0 >= 256u) return std::tuple{(w >> 17) & 0xFFu, (w >> 9) & 0xFFu, src0 - 256u};
    return std::nullopt;
  };

  std::vector<std::tuple<usize, u32, u32>> firsts;
  std::vector<std::tuple<usize, u32, u32, usize>> seconds;
  for (usize k = horizontal; k < end; ++k) {
    const auto m = mul(insns[k]);
    if (!m) continue;
    const auto [d, s1, s0] = *m;
    const std::array<std::pair<u32, u32>, 2> pairs{{{s0, s1}, {s1, s0}}};
    bool matched_first = false;
    for (const auto [g, c] : pairs) {
      if (lerp_on(k, g, 5) && !lerp_on(k, c, 5)) {
        firsts.emplace_back(k, d, c);
        matched_first = true;
        break;
      }
    }
    if (!matched_first) {
      for (const auto [a, h] : pairs) {
        const auto j = last_writer(k, a);
        if (j && lerp_on(k, h, 4) &&
            std::ranges::any_of(firsts, [&](const auto& f) { return std::get<0>(f) == *j; })) {
          seconds.emplace_back(k, d, a, *j);
          break;
        }
      }
    }
  }
  if (firsts.size() != 3 || seconds.size() != 3) return std::nullopt;
  std::vector<usize> paired;
  for (const auto& s : seconds) paired.push_back(std::get<3>(s));
  std::ranges::sort(paired);
  paired.erase(std::unique(paired.begin(), paired.end()), paired.end());
  if (paired.size() != 3) return std::nullopt;

  constexpr u32 kOne = 0xF2u;
  const auto op = [](u32 vdst, u32 vsrc1) { return 0x0E00'0000u | (vdst << 17) | (vsrc1 << 9) | kOne; };
  std::array<std::pair<usize, u32>, 6> out{};
  for (usize i = 0; i < 3; ++i) {
    out[i] = {insns[std::get<0>(firsts[i])].offset, op(std::get<1>(firsts[i]), std::get<2>(firsts[i]))};
    out[i + 3] = {insns[std::get<0>(seconds[i])].offset, op(std::get<1>(seconds[i]), std::get<2>(seconds[i]))};
  }
  return out;
}

std::optional<std::array<std::pair<usize, u32>, 6>> find_grid_gradient_muls(const NativeProgram& native) {
  if (native.stage != HwStage::Cs) return std::nullopt;
  const auto decoded = gfx10::decode(native.code);
  if (!decoded) return std::nullopt;
  const auto& insns = *decoded;
  const auto last_writer = [&](usize k, u32 r) -> std::optional<usize> {
    for (usize j = k; j > 0; --j) {
      if (writes_vgpr(insns[j - 1], r)) return j - 1;
    }
    return std::nullopt;
  };
  const auto lerp_on = [&](usize k, u32 r) -> std::optional<u32> {
    const auto j = last_writer(k, r);
    if (j && insns[*j].words.size() == 1 && (insns[*j].words[0] >> 25) == 0x2Bu) {
      return (insns[*j].words[0] >> 9) & 0xFFu;
    }
    return std::nullopt;
  };
  const auto sampled = [&](usize k, u32 r) {
    const auto j = last_writer(k, r);
    return j && !insns[*j].words.empty() && (insns[*j].words[0] >> 26) == 0x3Cu;
  };
  const auto mul = [](const gfx10::Instruction& i) -> std::optional<std::tuple<u32, u32, u32>> {
    if (i.words.size() != 1 || i.name() != "v_mul_legacy_f32") return std::nullopt;
    const u32 w = i.words[0];
    const u32 src0 = w & 0x1FFu;
    if ((w >> 25) == 0x07u && src0 >= 256u) return std::tuple{(w >> 17) & 0xFFu, (w >> 9) & 0xFFu, src0 - 256u};
    return std::nullopt;
  };

  std::vector<std::tuple<usize, u32, u32, u32>> firsts;
  std::vector<std::tuple<usize, u32, u32, usize, u32>> seconds;
  for (usize k = 0; k < insns.size(); ++k) {
    const auto m = mul(insns[k]);
    if (!m) continue;
    const auto [d, s1, s0] = *m;
    const std::array<std::pair<u32, u32>, 2> pairs{{{s0, s1}, {s1, s0}}};
    bool matched_first = false;
    for (const auto [g, c] : pairs) {
      if (const auto x = lerp_on(k, g); x && sampled(k, c)) {
        firsts.emplace_back(k, d, c, *x);
        matched_first = true;
        break;
      }
    }
    if (!matched_first) {
      for (const auto [a, h] : pairs) {
        const auto j = last_writer(k, a);
        const auto y = lerp_on(k, h);
        if (j && y && std::ranges::any_of(firsts, [&](const auto& f) { return std::get<0>(f) == *j; })) {
          seconds.emplace_back(k, d, a, *j, *y);
          break;
        }
      }
    }
  }
  if (firsts.size() != 3 || seconds.size() != 3) return std::nullopt;
  const u32 x = std::get<3>(firsts[0]);
  const u32 y = std::get<4>(seconds[0]);
  if (x == y) return std::nullopt;
  for (const auto& f : firsts)
    if (std::get<3>(f) != x) return std::nullopt;
  for (const auto& s : seconds)
    if (std::get<4>(s) != y) return std::nullopt;
  std::vector<usize> paired;
  for (const auto& s : seconds) paired.push_back(std::get<3>(s));
  std::ranges::sort(paired);
  paired.erase(std::unique(paired.begin(), paired.end()), paired.end());
  if (paired.size() != 3) return std::nullopt;

  constexpr u32 kOne = 0xF2u;
  const auto op = [](u32 vdst, u32 vsrc1) { return 0x0E00'0000u | (vdst << 17) | (vsrc1 << 9) | kOne; };
  std::array<std::pair<usize, u32>, 6> out{};
  for (usize i = 0; i < 3; ++i) {
    out[i] = {insns[std::get<0>(firsts[i])].offset, op(std::get<1>(firsts[i]), std::get<2>(firsts[i]))};
    out[i + 3] = {insns[std::get<0>(seconds[i])].offset, op(std::get<1>(seconds[i]), std::get<2>(seconds[i]))};
  }
  return out;
}

std::optional<std::array<std::pair<usize, u32>, 6>> gradient_muls(const NativeProgram& native) {
  if (auto p = find_postfx_gradient_muls(native)) return p;
  return find_grid_gradient_muls(native);
}

std::vector<std::pair<usize, u32>> dof_clamps(const NativeProgram& native) {
  constexpr u32 kMax = 0x41B8'0000u;  // 23.0
  constexpr u32 kMin = 0xC1B8'0000u;  // -23.0
  constexpr u32 kLiteral = 0xFFu;
  constexpr u32 kZero = 0x80u;
  std::vector<std::pair<usize, u32>> out;
  if (native.stage != HwStage::Ps && native.stage != HwStage::Cs) return out;
  const auto decoded = gfx10::decode(native.code);
  if (!decoded) return out;
  std::vector<u32> lows;
  for (const gfx10::Instruction& i : *decoded) {
    if (i.words.size() == 2 && i.words[1] == kMin && (i.words[0] & 0xFF80'FFFFu) == 0xBE80'03FFu) {
      lows.push_back((i.words[0] >> 16) & 0x7Fu);
    } else if (i.words.size() == 3 && i.words[2] == kMax && (i.words[0] >> 8) == 0x00D5'5700u &&
               (i.words[1] >> 27) == 0u) {
      const u32 low = (i.words[1] >> 9) & 0x1FFu;
      const u32 high = (i.words[1] >> 18) & 0x1FFu;
      if (high == kLiteral && (low == kZero || std::ranges::find(lows, low) != lows.end())) {
        const u32 mov = 0x7E00'0200u | ((i.words[0] & 0xFFu) << 17) | kZero;
        out.emplace_back(i.offset, mov);
        out.emplace_back(i.offset + 4, kNop);
        out.emplace_back(i.offset + 8, kNop);
      }
    }
  }
  return out;
}

std::optional<std::pair<usize, u32>> early_composite_heat_haze_branch(const NativeProgram& native) {
  if (native.stage != HwStage::Ps) return std::nullopt;
  const auto decoded = gfx10::decode(native.code);
  if (!decoded || decoded->size() < 11) return std::nullopt;
  const auto& insns = *decoded;
  for (usize i = 0; i + 11 <= insns.size(); ++i) {
    if (insns[i].name() != "s_buffer_load_dwordx2" || insns[i + 1].name() != "s_waitcnt" ||
        insns[i + 2].name() != "s_or_b32" || insns[i + 3].name() != "s_cmp_lg_u32" ||
        insns[i + 4].name() != "s_cselect_b32" || insns[i + 5].name() != "v_mov_b32" ||
        insns[i + 6].name() != "v_cmp_eq_u32" || insns[i + 7].name() != "v_mov_b32" ||
        insns[i + 8].name() != "v_mov_b32" || insns[i + 9].name() != "s_andn2_b64" ||
        insns[i + 10].name() != "s_cbranch_vccnz") {
      continue;
    }
    const auto f = gfx10::decode_fields(insns[i], native.wave64);
    const auto* smem = std::get_if<gfx10::fields::Smem>(&f);
    if (smem == nullptr || !smem->data || smem->data->kind != gfx10::Operand::Scalar || smem->data->dwords != 2 ||
        smem->offset != 0x118) {
      continue;
    }
    const auto& branch = insns[i + 10];
    if (branch.words.size() != 1) continue;
    const u32 word = branch.words[0];
    const u32 rel = word & 0xFFFFu;
    if ((word >> 16) != 0xBF87u || rel == 0 || rel >= 0x8000u) continue;
    return std::pair<usize, u32>{branch.offset, 0xBF82'0000u | rel};
  }
  return std::nullopt;
}

std::optional<std::pair<usize, u32>> scattering_heat_haze_guard(const NativeProgram& native) {
  constexpr u32 kThreshold = 0x3727'C5ACu;
  if (native.stage != HwStage::Cs) return std::nullopt;
  const auto decoded = gfx10::decode(native.code);
  if (!decoded || decoded->size() < 6) return std::nullopt;
  const auto& insns = *decoded;
  const bool has_threshold = std::ranges::any_of(insns, [](const gfx10::Instruction& i) {
    return i.name() == "v_cmpx_lt_f32" && i.words.size() == 2 && i.words[1] == kThreshold;
  });
  if (!has_threshold) return std::nullopt;
  for (usize i = 0; i + 6 <= insns.size(); ++i) {
    const auto& guard = insns[i];
    const auto& skip_if = insns[i + 1];
    const auto& zero = insns[i + 2];
    const auto& wait = insns[i + 3];
    const auto& flip = insns[i + 4];
    const auto& skip_else = insns[i + 5];
    if (skip_if.name() != "s_cbranch_execz" || skip_if.words.empty() || skip_if.words[0] != 0xBF88'0002u ||
        zero.name() != "v_mov_b32" || zero.words.size() != 1 || (zero.words[0] & 0xFE01'FFFFu) != 0x7E00'0280u ||
        wait.name() != "s_waitcnt" || flip.name() != "s_andn2_b64" || skip_else.name() != "s_cbranch_execz" ||
        skip_else.words.size() != 1) {
      continue;
    }
    const u32 else_w = skip_else.words[0];
    const u32 rel = else_w & 0xFFFFu;
    if ((else_w >> 16) != 0xBF88u || rel < 0x100u || rel >= 0x8000u) continue;
    if (guard.words.size() != 1) continue;
    const u32 gw = guard.words[0];
    if (guard.name() == "s_and_saveexec_b64" && (gw & 0xFF80'FFFFu) == 0xBE80'246Au) {
      const u32 sdst = (gw >> 16) & 0x7Fu;
      return std::pair<usize, u32>{guard.offset, 0xBE80'047Eu | (sdst << 16)};
    }
    if (guard.name() == "v_cmpx_eq_u32" && (gw & 0xFFFE'00FFu) == 0x7DA4'0080u) {
      return std::pair<usize, u32>{guard.offset, kNop};
    }
  }
  return std::nullopt;
}

std::optional<std::pair<usize, u32>> heat_haze_patch(const NativeProgram& native) {
  if (auto p = early_composite_heat_haze_branch(native)) return p;
  return scattering_heat_haze_guard(native);
}

std::vector<std::pair<usize, u32>> collect_patches(const NativeProgram& native, Strips strips) {
  std::vector<std::pair<usize, u32>> out;
  if (!strips.any() || ruled(native)) return out;
  if (strips.vignette) {
    if (auto p = vignette_branch(native)) out.push_back(*p);
  }
  if (strips.gradient) {
    if (auto p = gradient_muls(native)) out.insert(out.end(), p->begin(), p->end());
  }
  if (strips.dof) {
    auto p = dof_clamps(native);
    out.insert(out.end(), p.begin(), p.end());
  }
  if (strips.heat_haze) {
    if (auto p = heat_haze_patch(native)) out.push_back(*p);
  }
  return out;
}

}  // namespace

Entered::Entered(Strips strips) noexcept : before_(t_strips) { t_strips = strips; }
Entered::~Entered() { t_strips = before_; }

void apply(NativeProgram& native) {
  const auto found = collect_patches(native, t_strips);
  for (const auto [at, word] : found) {
    if (at + 4 <= native.code.size()) {
      native.code[at + 0] = static_cast<u8>(word & 0xFFu);
      native.code[at + 1] = static_cast<u8>((word >> 8) & 0xFFu);
      native.code[at + 2] = static_cast<u8>((word >> 16) & 0xFFu);
      native.code[at + 3] = static_cast<u8>((word >> 24) & 0xFFu);
    }
  }
}

Strips postfx_strips_for(std::span<const u8> container, Strips asked) {
  const Strips none{};
  if (!asked.any()) return none;
  const bool composite = container.size() <= 16'384 && contains_bytes(container, "Composite");
  const bool grid = asked.gradient && container.size() <= 65'536 &&
                    contains_bytes(container, "ComputeLuminanceBilateralGrid");
  bool dof = false;
  if (asked.dof && container.size() <= 16'384) {
    for (const std::string_view tag : {"CoC", "DOF", "Composite", "TileDownsample", "Downsample8x8"}) {
      if (contains_bytes(container, tag)) {
        dof = true;
        break;
      }
    }
  }
  const bool heat_haze = asked.heat_haze && container.size() <= 16'384 && contains_bytes(container, "HeatHaze");
  if (!composite && !grid && !dof && !heat_haze) return none;

  const auto c = Container::parse(container);
  if (!c) return none;
  const Part* dxil = c->part(fourcc::kDxil);
  if (dxil == nullptr) return none;
  const auto programs = native_programs(dxil->data);
  if (!programs) return none;

  const auto has_match = [&](const auto& pred) {
    for (const NativeProgram& p : *programs) {
      if (!ruled(p) && pred(p)) return true;
    }
    return false;
  };

  return Strips{
      .vignette = asked.vignette && composite && has_match([](const NativeProgram& p) {
                    return vignette_branch(p).has_value();
                  }),
      .gradient = asked.gradient && has_match([&](const NativeProgram& p) {
                    return (composite && find_postfx_gradient_muls(p).has_value()) ||
                           (grid && find_grid_gradient_muls(p).has_value());
                  }),
      .dof = dof && has_match([](const NativeProgram& p) { return !dof_clamps(p).empty(); }),
      .heat_haze = heat_haze && has_match([](const NativeProgram& p) { return heat_haze_patch(p).has_value(); }),
  };
}

}  // namespace larp::shader::emit::postfx
