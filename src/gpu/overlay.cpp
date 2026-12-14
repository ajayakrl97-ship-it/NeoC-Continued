// overlay.rs and overlay/font.rs with no device under them: a panel's fit,
// its drawing into pixels, the pixels' encoding for a back buffer and the
// squeeze that makes up for a window's stretch.
#include "larp/gpu/overlay.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace larp::gpu::overlay {

namespace {

// The columns kept clear between a row's left text and a value held against
// its right edge, by Panel::fit.
constexpr u16 kFitGap = 2;

// A cell of the grid before scaling: the smoothed glyph (10 x 18) and a
// pixel of space on either side and below it.
constexpr u32 kCellW = 12;
constexpr u32 kGlyphH = 18;
// Rows' heights before scaling, and the panel's margin.
constexpr u32 kRowH = 26;
constexpr u32 kTitleH = 34;
constexpr u32 kRuleH = 12;
constexpr u32 kMargin = 20;

using Rgb = std::array<u8, 3>;
constexpr Rgb kBackground = {16, 18, 24};
constexpr Rgb kBorder = {58, 74, 102};
constexpr Rgb kTitleBand = {26, 32, 46};
constexpr Rgb kSelectedBand = {36, 54, 86};
constexpr Rgb kRule = {46, 54, 70};
constexpr Rgb kMark = {238, 241, 246};

// The font: 5 x 9 a glyph, rows separated by `/`, from ' ' (0x20) to '~'.
constexpr usize kFontW = 5;
constexpr usize kFontH = 9;
constexpr const char* kGlyphs[95] = {
    "...../...../...../...../...../...../...../...../.....",  // space
    "..#../..#../..#../..#../..#../...../..#../...../.....",  // !
    ".#.#./.#.#./...../...../...../...../...../...../.....",  // "
    ".#.#./.#.#./#####/.#.#./#####/.#.#./.#.#./...../.....",  // #
    "..#../.####/#.#../.###./..#.#/####./..#../...../.....",  // $
    "##.../##..#/...#./..#../.#.../#..##/...##/...../.....",  // %
    ".##../#..#./#.#../.#.../#.#.#/#..#./.##.#/...../.....",  // &
    "..#../..#../...../...../...../...../...../...../.....",  // '
    "...#./..#../.#.../.#.../.#.../..#../...#./...../.....",  // (
    ".#.../..#../...#./...#./...#./..#../.#.../...../.....",  // )
    "...../..#../#.#.#/.###./#.#.#/..#../...../...../.....",  // *
    "...../..#../..#../#####/..#../..#../...../...../.....",  // +
    "...../...../...../...../...../..#../..#../.#.../.....",  // ,
    "...../...../...../#####/...../...../...../...../.....",  // -
    "...../...../...../...../...../...../..#../...../.....",  // .
    "...../....#/...#./..#../.#.../#..../...../...../.....",  // /
    ".###./#...#/#..##/#.#.#/##..#/#...#/.###./...../.....",  // 0
    "..#../.##../..#../..#../..#../..#../.###./...../.....",  // 1
    ".###./#...#/....#/...#./..#../.#.../#####/...../.....",  // 2
    "#####/...#./..#../...#./....#/#...#/.###./...../.....",  // 3
    "...#./..##./.#.#./#..#./#####/...#./...#./...../.....",  // 4
    "#####/#..../####./....#/....#/#...#/.###./...../.....",  // 5
    "..##./.#.../#..../####./#...#/#...#/.###./...../.....",  // 6
    "#####/....#/...#./..#../.#.../.#.../.#.../...../.....",  // 7
    ".###./#...#/#...#/.###./#...#/#...#/.###./...../.....",  // 8
    ".###./#...#/#...#/.####/....#/...#./.##../...../.....",  // 9
    "...../...../..#../...../...../..#../...../...../.....",  // :
    "...../...../..#../...../...../..#../.#.../...../.....",  // ;
    "...#./..#../.#.../#..../.#.../..#../...#./...../.....",  // <
    "...../...../#####/...../#####/...../...../...../.....",  // =
    ".#.../..#../...#./....#/...#./..#../.#.../...../.....",  // >
    ".###./#...#/....#/...#./..#../...../..#../...../.....",  // ?
    ".###./#...#/....#/.##.#/#.#.#/#.#.#/.###./...../.....",  // @
    ".###./#...#/#...#/#####/#...#/#...#/#...#/...../.....",  // A
    "####./#...#/#...#/####./#...#/#...#/####./...../.....",  // B
    ".###./#...#/#..../#..../#..../#...#/.###./...../.....",  // C
    "###../#..#./#...#/#...#/#...#/#..#./###../...../.....",  // D
    "#####/#..../#..../####./#..../#..../#####/...../.....",  // E
    "#####/#..../#..../####./#..../#..../#..../...../.....",  // F
    ".###./#...#/#..../#.###/#...#/#...#/.####/...../.....",  // G
    "#...#/#...#/#...#/#####/#...#/#...#/#...#/...../.....",  // H
    ".###./..#../..#../..#../..#../..#../.###./...../.....",  // I
    "..###/...#./...#./...#./...#./#..#./.##../...../.....",  // J
    "#...#/#..#./#.#../##.../#.#../#..#./#...#/...../.....",  // K
    "#..../#..../#..../#..../#..../#..../#####/...../.....",  // L
    "#...#/##.##/#.#.#/#.#.#/#...#/#...#/#...#/...../.....",  // M
    "#...#/#...#/##..#/#.#.#/#..##/#...#/#...#/...../.....",  // N
    ".###./#...#/#...#/#...#/#...#/#...#/.###./...../.....",  // O
    "####./#...#/#...#/####./#..../#..../#..../...../.....",  // P
    ".###./#...#/#...#/#...#/#.#.#/#..#./.##.#/...../.....",  // Q
    "####./#...#/#...#/####./#.#../#..#./#...#/...../.....",  // R
    ".####/#..../#..../.###./....#/....#/####./...../.....",  // S
    "#####/..#../..#../..#../..#../..#../..#../...../.....",  // T
    "#...#/#...#/#...#/#...#/#...#/#...#/.###./...../.....",  // U
    "#...#/#...#/#...#/#...#/#...#/.#.#./..#../...../.....",  // V
    "#...#/#...#/#...#/#.#.#/#.#.#/#.#.#/.#.#./...../.....",  // W
    "#...#/#...#/.#.#./..#../.#.#./#...#/#...#/...../.....",  // X
    "#...#/#...#/#...#/.#.#./..#../..#../..#../...../.....",  // Y
    "#####/....#/...#./..#../.#.../#..../#####/...../.....",  // Z
    ".###./.#.../.#.../.#.../.#.../.#.../.###./...../.....",  // [
    "...../#..../.#.../..#../...#./....#/...../...../.....",  // backslash
    ".###./...#./...#./...#./...#./...#./.###./...../.....",  // ]
    "..#../.#.#./#...#/...../...../...../...../...../.....",  // ^
    "...../...../...../...../...../...../#####/...../.....",  // _
    ".#.../..#../...../...../...../...../...../...../.....",  // `
    "...../...../.###./....#/.####/#...#/.####/...../.....",  // a
    "#..../#..../#.##./##..#/#...#/#...#/####./...../.....",  // b
    "...../...../.###./#..../#..../#...#/.###./...../.....",  // c
    "....#/....#/.##.#/#..##/#...#/#...#/.####/...../.....",  // d
    "...../...../.###./#...#/#####/#..../.###./...../.....",  // e
    "..##./.#..#/.#.../###../.#.../.#.../.#.../...../.....",  // f
    "...../...../.####/#...#/#...#/#...#/.####/....#/.###.",  // g
    "#..../#..../#.##./##..#/#...#/#...#/#...#/...../.....",  // h
    "..#../...../.##../..#../..#../..#../.###./...../.....",  // i
    "...#./...../..##./...#./...#./...#./...#./#..#./.##..",  // j
    "#..../#..../#..#./#.#../##.../#.#../#..#./...../.....",  // k
    ".##../..#../..#../..#../..#../..#../.###./...../.....",  // l
    "...../...../##.#./#.#.#/#.#.#/#.#.#/#.#.#/...../.....",  // m
    "...../...../#.##./##..#/#...#/#...#/#...#/...../.....",  // n
    "...../...../.###./#...#/#...#/#...#/.###./...../.....",  // o
    "...../...../####./#...#/#...#/#...#/####./#..../#....",  // p
    "...../...../.####/#...#/#...#/#...#/.####/....#/....#",  // q
    "...../...../#.##./##..#/#..../#..../#..../...../.....",  // r
    "...../...../.###./#..../.###./....#/####./...../.....",  // s
    ".#.../.#.../###../.#.../.#.../.#..#/..##./...../.....",  // t
    "...../...../#...#/#...#/#...#/#..##/.##.#/...../.....",  // u
    "...../...../#...#/#...#/#...#/.#.#./..#../...../.....",  // v
    "...../...../#...#/#...#/#.#.#/#.#.#/.#.#./...../.....",  // w
    "...../...../#...#/.#.#./..#../.#.#./#...#/...../.....",  // x
    "...../...../#...#/#...#/#...#/#...#/.####/....#/.###.",  // y
    "...../...../#####/...#./..#../.#.../#####/...../.....",  // z
    "...#./..#../..#../.#.../..#../..#../...#./...../.....",  // {
    "..#../..#../..#../..#../..#../..#../..#../...../.....",  // |
    ".#.../..#../..#../...#./..#../..#../.#.../...../.....",  // }
    "...../...../.#.../#.#.#/...#./...../...../...../.....",  // ~
};

std::array<u8, kFontH> font_rows(char32_t c) noexcept {
  if (c < 0x20 || c >= 0x7F) return {0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F, 0, 0};
  std::array<u8, kFontH> out{};
  const char* text = kGlyphs[c - 0x20];
  usize row = 0;
  u8 bits = 0;
  for (; *text != '\0' && row < kFontH; ++text) {
    if (*text == '/') {
      out[row++] = bits;
      bits = 0;
    } else {
      bits = static_cast<u8>((bits << 1) | (*text == '#' ? 1 : 0));
    }
  }
  if (row < kFontH) out[row] = bits;
  return out;
}

// f32 `round() as u32` / `as usize` of the Rust: NaN and what is below zero
// are 0, what is past the type's most is the most.
u32 to_u32(f32 v) noexcept {
  if (!(v > 0.0f)) return 0;
  if (v >= 4294967296.0f) return 0xffff'ffffu;
  return static_cast<u32>(v);
}
u8 to_u8(f32 v) noexcept {
  if (!(v > 0.0f)) return 0;
  if (v >= 255.0f) return 255;
  return static_cast<u8>(v);
}
// f32::clamp (a NaN stays one).
f32 clamp(f32 v, f32 lo, f32 hi) noexcept { return v < lo ? lo : v > hi ? hi : v; }

// Where the first row starts before scaling: a title row against the border,
// any other a margin below it.
u32 top_of(const Panel& panel, const detail::Look& look) noexcept {
  return !panel.rows.empty() && panel.rows.front().band.kind == Band::Title ? 1 : look.margin;
}

Rgb mix(Rgb under, Rgb colour, f32 cover) noexcept {
  Rgb out{};
  for (usize n = 0; n < 3; ++n) {
    const f32 u = static_cast<f32>(under[n]);
    out[n] = to_u8(std::round(u + (static_cast<f32>(colour[n]) - u) * cover));
  }
  return out;
}

struct Tap {
  usize from;
  f32 weight;
};

// Each of `to` taking the mean of the `from` it covers, along one axis.
std::vector<std::vector<Tap>> weights(usize from, usize to) {
  const f32 step = static_cast<f32>(from) / static_cast<f32>(to);
  std::vector<std::vector<Tap>> out(to);
  for (usize i = 0; i < to; ++i) {
    const f32 a = static_cast<f32>(i) * step;
    const f32 b = static_cast<f32>(i + 1) * step;
    const usize first = to_u32(std::floor(a));
    const usize last = std::min<usize>(to_u32(std::ceil(b)), from);
    for (usize j = first; j < last; ++j) {
      const f32 wt = std::min(static_cast<f32>(j + 1), b) - std::max(static_cast<f32>(j), a);
      if (wt > 0.0f) out[i].push_back({j, wt / step});
    }
  }
  return out;
}

// The pixels of `N` channels, `w` x `h`, made `nw` x `nh`.
template <usize N>
std::vector<std::array<u8, N>> resample(const std::vector<std::array<u8, N>>& from, usize w, usize h, usize nw,
                                        usize nh) {
  const auto wx = weights(w, nw);
  const auto wy = weights(h, nh);
  std::vector<std::array<f32, N>> across(nw * h);
  for (usize y = 0; y < h; ++y) {
    for (usize x = 0; x < nw; ++x) {
      std::array<f32, N> sum{};
      for (const Tap& tap : wx[x]) {
        const auto& p = from[y * w + tap.from];
        for (usize n = 0; n < N; ++n) sum[n] += static_cast<f32>(p[n]) * tap.weight;
      }
      across[y * nw + x] = sum;
    }
  }
  std::vector<std::array<u8, N>> pixels(nw * nh);
  for (usize y = 0; y < nh; ++y) {
    for (usize x = 0; x < nw; ++x) {
      std::array<f32, N> sum{};
      for (const Tap& tap : wy[y]) {
        const auto& p = across[tap.from * nw + x];
        for (usize n = 0; n < N; ++n) sum[n] += p[n] * tap.weight;
      }
      for (usize n = 0; n < N; ++n) pixels[y * nw + x][n] = to_u8(clamp(std::round(sum[n]), 0.0f, 255.0f));
    }
  }
  return pixels;
}

}  // namespace

Panel Panel::fit(u16 least) && {
  const u16 edge = columns;
  const auto width = [](const Row& row, usize i) {
    const u16 big = row.band.kind == Band::Head && i == 0 ? 2 : 1;
    return static_cast<u16>(static_cast<u16>(detail::display_width(row.spans[i].text)) * big);
  };
  u16 wanted = std::max(edge, least);
  for (const Row& row : rows) {
    if (row.band.kind == Band::Bars || row.band.kind == Band::Meter || row.band.kind == Band::Rule) continue;
    std::vector<std::pair<u16, u16>> spans;
    spans.reserve(row.spans.size());
    for (usize i = 0; i < row.spans.size(); ++i)
      spans.emplace_back(row.spans[i].column, static_cast<u16>(row.spans[i].column + width(row, i)));
    std::ranges::sort(spans);
    u16 reach = 0;
    for (const auto& [start, end] : spans) {
      if (end == edge && start > 0 && reach > 0) {
        // Moved out by what it lacks, it ends that far past the edge.
        const u16 need = static_cast<u16>(reach + kFitGap);
        wanted = std::max(wanted, static_cast<u16>(edge + (need > start ? need - start : 0)));
      } else {
        wanted = std::max(wanted, end);
      }
      reach = std::max(reach, end);
    }
  }
  const u16 moved = static_cast<u16>(wanted - edge);
  if (moved > 0) {
    for (Row& row : rows)
      for (usize i = 0; i < row.spans.size(); ++i)
        if (static_cast<u16>(row.spans[i].column + width(row, i)) == edge && row.spans[i].column > 0)
          row.spans[i].column = static_cast<u16>(row.spans[i].column + moved);
  }
  columns = wanted;
  return std::move(*this);
}

namespace detail {

u32 char_width(char32_t c) noexcept {
  const u32 cp = static_cast<u32>(c);
  const auto in = [cp](u32 lo, u32 hi) { return cp >= lo && cp <= hi; };
  return in(0x1100, 0x115F) || in(0x2E80, 0x303E) || in(0x3040, 0xA4CF) || in(0xAC00, 0xD7A3) || in(0xF900, 0xFAFF) ||
                 in(0xFE10, 0xFE6F) || in(0xFF00, 0xFF60) || in(0xFFE0, 0xFFE6) || in(0x20000, 0x2FFFD)
             ? 2
             : 1;
}

std::u32string chars(std::string_view text) {
  std::u32string out;
  out.reserve(text.size());
  for (usize i = 0; i < text.size();) {
    const u8 b = static_cast<u8>(text[i]);
    usize len = 1;
    char32_t c = b;
    if (b >= 0xF0) {
      len = 4;
      c = b & 0x07;
    } else if (b >= 0xE0) {
      len = 3;
      c = b & 0x0F;
    } else if (b >= 0xC0) {
      len = 2;
      c = b & 0x1F;
    }
    for (usize k = 1; k < len && i + k < text.size(); ++k) c = (c << 6) | (static_cast<u8>(text[i + k]) & 0x3F);
    out.push_back(c);
    i += len;
  }
  return out;
}

usize display_width(std::string_view text) noexcept {
  usize width = 0;
  for (usize i = 0; i < text.size();) {
    const u8 b = static_cast<u8>(text[i]);
    usize len = 1;
    char32_t c = b;
    if (b >= 0xF0) {
      len = 4;
      c = b & 0x07;
    } else if (b >= 0xE0) {
      len = 3;
      c = b & 0x0F;
    } else if (b >= 0xC0) {
      len = 2;
      c = b & 0x1F;
    }
    for (usize k = 1; k < len && i + k < text.size(); ++k) c = (c << 6) | (static_cast<u8>(text[i + k]) & 0x3F);
    width += char_width(c);
    i += len;
  }
  return width;
}

Glyph glyph(char32_t c) noexcept {
  const auto rows = font_rows(c);
  const auto at = [&](int x, int y) {
    return x >= 0 && x < static_cast<int>(kFontW) && y >= 0 && y < static_cast<int>(kFontH) &&
           ((rows[static_cast<usize>(y)] >> (static_cast<int>(kFontW) - 1 - x)) & 1) != 0;
  };
  Glyph out{};
  for (int y = 0; y < static_cast<int>(kFontH); ++y) {
    for (int x = 0; x < static_cast<int>(kFontW); ++x) {
      // Scale2x: each pixel becomes four, a corner taking the colour of the
      // two neighbours beside it when those agree and the two across
      // disagree.
      const bool p = at(x, y);
      const bool up = at(x, y - 1), left = at(x - 1, y), right = at(x + 1, y), down = at(x, y + 1);
      const bool e0 = left == up && left != down && up != right ? up : p;
      const bool e1 = up == right && up != left && right != down ? right : p;
      const bool e2 = down == left && down != right && left != up ? left : p;
      const bool e3 = right == down && right != up && down != left ? down : p;
      const usize ox = 2 * static_cast<usize>(x), oy = 2 * static_cast<usize>(y);
      out[oy][ox] = e0;
      out[oy][ox + 1] = e1;
      out[oy + 1][ox] = e2;
      out[oy + 1][ox + 1] = e3;
    }
  }
  return out;
}

Look Look::menu(u32 s) noexcept { return Look{static_cast<f32>(s), kMargin, kRowH, true}; }
Look Look::corner(f32 s) noexcept { return Look{s, 12, 22, false}; }
u32 Look::px(u32 v) const noexcept { return to_u32(std::round(static_cast<f32>(v) * scale)); }

std::array<u8, 3> tone(Tone of) noexcept {
  switch (of.kind) {
    case Tone::Heading:
      return {238, 241, 246};
    case Tone::Text:
      return {214, 220, 230};
    case Tone::Dim:
      return {128, 138, 152};
    case Tone::Value:
      return {146, 210, 255};
    case Tone::Fixed:
      return {228, 182, 100};
    case Tone::Now:
      return {132, 204, 148};
    case Tone::Later:
      return {212, 170, 112};
    case Tone::Rgb:
      break;
  }
  return of.rgb;
}

u32 row_height(const Band& band, const Look& look) noexcept {
  switch (band.kind) {
    case Band::Title:
      return kTitleH;
    case Band::Rule:
      return kRuleH;
    case Band::Bars:
    case Band::Head:
      return 2 * look.row;
    case Band::Meter:
      return u32{band.thick} + 3;
    case Band::Plain:
    case Band::Selected:
      break;
  }
  return look.row;
}

std::pair<u32, u32> size(const Panel& panel, const Look& look) noexcept {
  const u32 width = 2 * look.margin + u32{panel.columns} * kCellW;
  u32 height = top_of(panel, look) + look.margin;
  for (const Row& row : panel.rows) height += row_height(row.band, look);
  return {width, height};
}

u32 scale(const Panel& panel, u32 width, u32 height) noexcept {
  const auto [w, h] = size(panel, Look::menu(1));
  u32 s = std::max<u32>(height / 1080, 1);
  while (s > 0 && (w * s > width || h * s > height)) --s;
  return s;
}

// An edge is its place before scaling times the look's scale, rounded to a
// pixel. A glyph's pixels are laid over the picture by how much of each of
// the picture's they cover, so text keeps its shape at a scale that is not
// whole; at a whole scale every pixel is covered wholly or not at all.
Picture raster(const Panel& panel, Look look, bool traditional_cjk) {
  const auto [w, h] = size(panel, look);
  const auto px = [&](u32 v) { return look.px(v); };
  const u32 width = std::max<u32>(px(w), 1);
  const u32 height = std::max<u32>(px(h), 1);
  const u32 one = std::max<u32>(px(1), 1);
  std::vector<Rgb> pixels(usize{width} * height, kBackground);
  const auto fill = [&](u32 x0, u32 y0, u32 x1, u32 y1, Rgb colour) {
    x0 = std::min(x0, width);
    x1 = std::min(x1, width);
    y1 = std::min(y1, height);
    for (u32 y = y0; y < y1; ++y) {
      const usize row = usize{y} * width;
      if (x0 < x1) std::fill(pixels.begin() + static_cast<std::ptrdiff_t>(row + x0), pixels.begin() + static_cast<std::ptrdiff_t>(row + x1), colour);
    }
  };
  if (look.border) {
    fill(0, 0, width, one, kBorder);
    fill(0, height - one, width, height, kBorder);
    fill(0, 0, one, height, kBorder);
    fill(width - one, 0, width, height, kBorder);
  }
  u32 y = top_of(panel, look);
  // Text, drawn once the bands are down: column, top before scaling, the
  // glyphs' size (1, or 2 for a head row's first span), text, colour.
  struct Text {
    u32 column;
    u32 top;
    u32 big;
    std::string_view text;
    Rgb colour;
  };
  std::vector<Text> texts;
  for (const Row& row : panel.rows) {
    const u32 rh = row_height(row.band, look);
    const u32 y0 = px(y), y1 = px(y + rh);
    switch (row.band.kind) {
      case Band::Title:
        fill(one, y0, width - one, y1, kTitleBand);
        break;
      case Band::Selected:
        fill(px(look.margin / 2), y0, width - px(look.margin / 2), y1, kSelectedBand);
        break;
      case Band::Rule: {
        const u32 line = px(y + rh / 2);
        fill(px(look.margin), line, width - px(look.margin), line + one, kRule);
        break;
      }
      case Band::Bars: {
        // A baseline, and the bars standing on it in slots of three (two of
        // bar, one of gap) before scaling.
        const u32 left = look.margin, right = w - look.margin;
        const u32 base = y + rh - 1;
        fill(px(left), px(base), px(right), y1, kRule);
        const usize shown = std::min<usize>(row.band.bars.size(), (right - left) / 3);
        u32 x = right - static_cast<u32>(shown) * 3;
        for (usize i = row.band.bars.size() - shown; i < row.band.bars.size(); ++i) {
          const auto& [tall, tone_of] = row.band.bars[i];
          const u32 bar = std::max<u32>(u32{tall} * (rh - 2) / 255, tall > 0 ? 1 : 0);
          fill(px(x), px(base - bar), px(x + 2), px(base), tone(tone_of));
          x += 3;
        }
        y += rh;
        continue;
      }
      case Band::Meter: {
        const u32 left = px(look.margin), right = px(w - look.margin);
        const u32 top = px(y + 1);
        const u32 bottom = std::max(px(y + 1 + u32{row.band.thick}), top + 1);
        fill(left, top, right, bottom, kRule);
        const auto along = [&](u64 at) { return left + static_cast<u32>(at * u64{right - left} / 0xffff); };
        u64 at = 0;
        for (const auto& [len, colour] : row.band.parts) {
          const u64 next = std::min<u64>(at + len, 0xffff);
          fill(along(at), top, along(next), bottom, colour);
          at = next;
        }
        if (row.band.mark) {
          const u32 x = std::min(along(*row.band.mark), right - one);
          fill(x, y0, x + one, y1, kMark);
        }
        y += rh;
        continue;
      }
      case Band::Plain:
      case Band::Head:
        break;
    }
    // Glyphs sit in the middle of their row. In a head row the first span's
    // are twice the size and the others stand on its baseline (a glyph's is
    // 14 of its 18 rows down).
    const bool head = row.band.kind == Band::Head;
    const u32 glyphs = kGlyphH * (head ? 2 : 1);
    const u32 first = y + (rh > glyphs ? rh - glyphs : 0) / 2;
    for (usize n = 0; n < row.spans.size(); ++n) {
      const Span& span = row.spans[n];
      const u32 big = head && n == 0 ? 2 : 1;
      const u32 at = head && n != 0 ? first + 14 : first;
      texts.push_back({span.column, at, big, span.text, tone(span.tone)});
    }
    y += rh;
  }
  for (const Text& t : texts) {
    u32 col = t.column;
    for (const char32_t c : chars(t.text)) {
      const u32 cw = char_width(c) * t.big;
      if (col + cw > u32{panel.columns}) break;
      if (c == U' ') {
        col += cw;
        continue;
      }
      if (c < 0x80) {
        const Glyph g = glyph(c);
        const u32 left = look.margin + col * kCellW + t.big;
        // The picture's pixels for one of the glyph's.
        const f32 k = look.scale * static_cast<f32>(t.big);
        const u32 x0 = px(left), y0 = px(t.top);
        const u32 x1 = std::min(px(left + 10 * t.big), width);
        const u32 y1 = std::min(px(t.top + kGlyphH * t.big), height);
        for (u32 py = y0; py < y1; ++py) {
          const f32 v0 = static_cast<f32>(py - y0) / k, v1 = static_cast<f32>(py + 1 - y0) / k;
          for (u32 x = x0; x < x1; ++x) {
            const f32 u0 = static_cast<f32>(x - x0) / k, u1 = static_cast<f32>(x + 1 - x0) / k;
            f32 cover = 0.0f;
            const usize gy1 = std::min<usize>(g.size(), to_u32(std::ceil(v1)));
            for (usize gy = to_u32(v0); gy < gy1; ++gy) {
              const f32 tall = std::min(v1, static_cast<f32>(gy) + 1.0f) - std::max(v0, static_cast<f32>(gy));
              const usize gx1 = std::min<usize>(g[gy].size(), to_u32(std::ceil(u1)));
              for (usize gx = to_u32(u0); gx < gx1; ++gx)
                if (g[gy][gx]) cover += tall * (std::min(u1, static_cast<f32>(gx) + 1.0f) - std::max(u0, static_cast<f32>(gx)));
            }
            cover = clamp(cover / ((u1 - u0) * (v1 - v0)), 0.0f, 1.0f);
            if (cover > 0.0f) {
              const usize at = usize{py} * width + x;
              pixels[at] = mix(pixels[at], t.colour, cover);
            }
          }
        }
      } else {
        const u32 left = look.margin + col * kCellW;
        const u32 x0 = px(left), y0 = px(t.top);
        const u32 cell_w_px = std::max<u32>(px(cw * kCellW), 1);
        const u32 cell_h_px = std::max<u32>(px(kGlyphH * t.big), 1);
        if (const auto mask = rasterize_unicode(c, cell_w_px, cell_h_px, traditional_cjk)) {
          const u32 x1 = std::min(x0 + cell_w_px, width);
          const u32 y1 = std::min(y0 + cell_h_px, height);
          for (u32 py = y0; py < y1; ++py) {
            const usize my = py - y0;
            for (u32 x = x0; x < x1; ++x) {
              const usize mx = x - x0;
              const u8 alpha = (*mask)[my * cell_w_px + mx];
              if (alpha > 0) {
                const f32 cover = static_cast<f32>(alpha) / 255.0f;
                const usize at = usize{py} * width + x;
                pixels[at] = mix(pixels[at], t.colour, cover);
              }
            }
          }
        }
      }
      col += cw;
    }
  }
  return Picture{width, height, std::move(pixels), std::nullopt};
}

usize texel_bytes(Texel texel) noexcept { return texel == Texel::Rgba16f ? 8 : 4; }

std::optional<Texel> texel_of(u32 format) noexcept {
  switch (format) {
    case 28:  // DXGI_FORMAT_R8G8B8A8_UNORM
      return Texel::Rgba8;
    case 87:  // DXGI_FORMAT_B8G8R8A8_UNORM
      return Texel::Bgra8;
    case 24:  // DXGI_FORMAT_R10G10B10A2_UNORM
      return Texel::Rgb10a2;
    case 10:  // DXGI_FORMAT_R16G16B16A16_FLOAT
      return Texel::Rgba16f;
    default:
      return std::nullopt;
  }
}

u16 half(f32 v) noexcept {
  if (v <= 0.0f) return 0;
  const u32 bits = std::bit_cast<u32>(v);
  const i32 exp = static_cast<i32>((bits >> 23) & 0xFF) - 127 + 15;
  if (exp <= 0) return 0;
  return static_cast<u16>((static_cast<u16>(exp) << 10) | static_cast<u16>((bits >> 13) & 0x3FF));
}

// The colours are display values: stored as they are in the eight- and
// ten-bit formats (which the title's frame fills with display values), made
// linear for the float one.
void encode(const Picture& picture, Texel texel, u8* to, usize pitch) {
  const auto linear = [](u8 v) {
    const f32 c = static_cast<f32>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
  };
  for (usize y = 0; y < picture.height; ++y) {
    const std::array<u8, 3>* row = picture.pixels.data() + y * picture.width;
    u8* out = to + y * pitch;
    for (usize x = 0; x < picture.width; ++x) {
      const u8 r = row[x][0], g = row[x][1], b = row[x][2];
      switch (texel) {
        case Texel::Rgba8: {
          const u8 v[4] = {r, g, b, 255};
          std::memcpy(out + 4 * x, v, 4);
          break;
        }
        case Texel::Bgra8: {
          const u8 v[4] = {b, g, r, 255};
          std::memcpy(out + 4 * x, v, 4);
          break;
        }
        case Texel::Rgb10a2: {
          const auto ten = [](u8 c) { return u32{c} * 1023 / 255; };
          const u32 v = ten(r) | ten(g) << 10 | ten(b) << 20 | 3u << 30;
          std::memcpy(out + 4 * x, &v, 4);
          break;
        }
        case Texel::Rgba16f: {
          const u16 v[4] = {half(linear(r)), half(linear(g)), half(linear(b)), half(1.0f)};
          std::memcpy(out + 8 * x, v, 8);
          break;
        }
      }
    }
  }
}

// The window stretches the swap chain's buffer to another shape (a monitor
// wider than 16:9), and the title's picture is drawn narrower to make up for
// it (planes::aspect_viewport); so is a panel, or the window would stretch
// it.
Picture squeeze(Picture picture, f32 fx, f32 fy) {
  const usize w = picture.width, h = picture.height;
  const usize nw = std::clamp<usize>(to_u32(std::round(static_cast<f32>(w) * fx)), 1, std::max<usize>(w, 1));
  const usize nh = std::clamp<usize>(to_u32(std::round(static_cast<f32>(h) * fy)), 1, std::max<usize>(h, 1));
  if (nw == w && nh == h) return picture;
  Picture out;
  out.width = static_cast<u32>(nw);
  out.height = static_cast<u32>(nh);
  if (picture.rgba) {
    out.rgba = resample<4>(*picture.rgba, w, h, nw, nh);
    out.pixels.reserve(out.rgba->size());
    for (const auto& p : *out.rgba) out.pixels.push_back({p[0], p[1], p[2]});
  } else {
    out.pixels = resample<3>(picture.pixels, w, h, nw, nh);
  }
  return out;
}

std::pair<u32, u32> squeeze_of(u32 width, u32 height, std::optional<std::pair<f32, f32>> viewport) noexcept {
  if (!viewport || width == 0 || height == 0) return {4096, 4096};
  const auto part = [](f32 of, u32 whole) {
    return to_u32(clamp(std::round((of / static_cast<f32>(whole)) * 4096.0f), 256.0f, 4096.0f));
  };
  return {part(viewport->first, width), part(viewport->second, height)};
}

// The monitor's scale for text (its DPI over 96) times how much the picture
// is stretched into the window, so that the panel is as large on the screen
// as the system's setting asks of text. At 96 DPI it is 3/4: the font's
// lines are 18 pixels, a little above the system's own text. In eighths, so
// that the panel's edges fall the same from one drawing to the next.
f32 corner_scale_of(u32 dpi, u32 client_height, u32 back_height) noexcept {
  constexpr f32 kAt96Dpi = 0.75f;
  const f32 stretch = client_height > 0 ? static_cast<f32>(back_height) / static_cast<f32>(client_height) : 1.0f;
  return clamp(std::round(static_cast<f32>(dpi) / 96.0f * kAt96Dpi * stretch * 8.0f) / 8.0f, 0.5f, 4.0f);
}

std::array<u32, 8> blend_words(u32 format, bool hdr, f32 paper_white, std::pair<u32, u32> at, u32 pitch,
                               std::pair<u32, u32> size) noexcept {
  const u32 linear = format == 10 ? 1 : 0;       // DXGI_FORMAT_R16G16B16A16_FLOAT
  const u32 pq = format == 24 && hdr ? 1 : 0;    // DXGI_FORMAT_R10G10B10A2_UNORM
  return {at.first, at.second, pitch,  linear, std::max<u32>(size.first, 1), std::max<u32>(size.second, 1),
          pq,       std::bit_cast<u32>(paper_white)};
}

}  // namespace detail

}  // namespace larp::gpu::overlay
