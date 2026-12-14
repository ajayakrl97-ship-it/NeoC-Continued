// Panels of text the layer draws over the frame it presents (port of
// larp-gpu overlay.rs and overlay/): the settings menu in the middle, the
// performance panel (overlay_perf.h) in a corner, and the pipelines' progress
// in the middle of the top, each shown and hidden on its own. Drawn on the
// host side, at the output size, after the title's frame is copied into the
// swap chain's buffer.
//
// A panel is opaque. It is drawn into pixels on the processor once per
// change of its content, into an upload buffer of its own, and each present
// while it shows copies that buffer into the back buffer
// (CopyTextureRegion). A picture painted by its owner (the small performance
// panel) carries an alpha and is blended over the frame where the pass for
// it can be made. With none shown, the present reads one flag and nothing
// else is done.
//
// Tone's first seven values and Band's first four are those of the settings
// menu's own panel (hle/settings_menu.h), in its order.
//
// The host's upload buffers, shader compiler, render target slots, the shown
// window's DPI and larp-core's texts go through present::PresentHooks.
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/core/base.h"

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace larp::gpu::overlay {

// The colour of a span of text.
struct Tone {
  enum Kind : u8 {
    Heading,
    Text,
    Dim,
    Value,  // a value as it stands
    Fixed,  // a value fixed elsewhere (by the environment)
    Now,    // "takes effect at once"
    Later,  // "takes effect at the next start"
    Rgb,    // a colour of its own (the performance panel's memory pools)
  };
  Kind kind = Text;
  std::array<u8, 3> rgb{};  // Rgb's

  constexpr Tone() = default;
  constexpr Tone(Kind k) : kind(k) {}  // NOLINT: a tone is its kind, but for Rgb
  static constexpr Tone colour(std::array<u8, 3> c) {
    Tone t(Rgb);
    t.rgb = c;
    return t;
  }
  bool operator==(const Tone&) const = default;
};

// What a row is, which sets its height and its background.
struct Band {
  enum Kind : u8 {
    Plain,
    Title,     // the panel's title row
    Selected,  // the row the cursor is on
    Rule,      // a thin row with a line across
    // A bar graph across the row, oldest bar first, the newest against the
    // right margin: each bar's height (255 the row's) and colour (`bars`).
    // Its spans are not drawn.
    Bars,
    // A row of two lines' height whose first span is drawn at twice the size
    // (each of its characters takes two columns); the other spans stand on
    // its baseline.
    Head,
    // A thin bar across the row, `thick` pixels high before scaling, a pixel
    // below the row's top: a dim track, the `parts` laid on it from the left
    // (each's length in 65,535ths of the track, and its colour), and a light
    // mark across the row's height at `mark` (the same scale). The row is
    // three pixels higher than the bar. Its spans are not drawn.
    Meter,
  };
  Kind kind = Plain;
  std::vector<std::pair<u8, Tone>> bars;
  std::vector<std::pair<u16, std::array<u8, 3>>> parts;
  std::optional<u16> mark;
  u8 thick = 0;

  Band() = default;
  Band(Kind k) : kind(k) {}  // NOLINT
  bool operator==(const Band&) const = default;
};

// Text at a column of the panel's grid.
struct Span {
  u16 column = 0;
  std::string text;
  Tone tone;
  bool operator==(const Span&) const = default;
};

struct Row {
  Band band;
  std::vector<Span> spans;
  bool operator==(const Row&) const = default;
};

// A panel: rows of spans on a grid `columns` characters wide (what is past
// the edge is cut).
struct Panel {
  u16 columns = 0;
  std::vector<Row> rows;
  bool operator==(const Panel&) const = default;

  // Widens the panel to what its rows need, at least `least` columns, and
  // moves every span held against the right edge (its last column the
  // edge's) out with it. A row needs a span that ends past the edge, and a
  // value at the edge two columns clear of the text before it: translated
  // labels run longer than the English ones the widths were chosen for. A
  // head row's first span takes two columns a character.
  [[nodiscard]] Panel fit(u16 least) &&;
};

// A picture painted for an output: its size and its pixels (RGBA in display
// values, rows top to bottom; the alpha is how solid each pixel is over the
// frame).
struct Painted {
  u32 width = 0;
  u32 height = 0;
  std::vector<std::array<u8, 4>> pixels;
};
// Paints a picture for an output `width` x `height`, or none if it does not
// fit.
using Painter = std::shared_ptr<const std::function<std::optional<Painted>(u32 width, u32 height)>>;

// Shows `panel` in the middle from the next present on, in place of the one
// shown there.
void show(Panel panel);
// Shows in the middle, from the next present on, the picture `painter`
// paints for the output (called again on each show and output change).
void show_painted(Painter painter);
// Shows no panel in the middle from the next present on.
void hide();
// The same for the top left corner (or the corner the settings chose) ...
void show_painted_in_corner(Painter painter);
void show_in_corner(Panel panel);
void hide_corner();
// ... and for the middle of the top.
void show_at_top(Panel panel);
void show_painted_at_top(Painter painter);
void hide_top();

// Whether a panel is to be drawn.
[[nodiscard]] bool shown() noexcept;

// Records into `list` the copies of the panels shown into `back` (in the
// copy-destination state, `width` x `height` of the DXGI_FORMAT `format`),
// drawing a panel first if it changed. Returns the buffers copied from (a
// reference each, the caller's), which the caller keeps until the list has
// run; empty if nothing was recorded.
[[nodiscard]] std::vector<ID3D12Resource*> record(ID3D12Device* device, ID3D12GraphicsCommandList* list,
                                                  ID3D12Resource* back, u32 format, u32 width, u32 height);

namespace detail {

// larp-core i18n.rs: the columns a character takes (2 for CJK and
// full-width ones, else 1), and a text's.
[[nodiscard]] u32 char_width(char32_t c) noexcept;
[[nodiscard]] usize display_width(std::string_view text) noexcept;
// A UTF-8 text's characters (Rust's `chars()` of a valid string).
[[nodiscard]] std::u32string chars(std::string_view text);

// font.rs: a character's glyph, 10 x 18, each of the font's 5 x 9 pixels
// made four by Scale2x. Characters outside ASCII's printable ones are a box.
using Glyph = std::array<std::array<bool, 10>, 18>;
[[nodiscard]] Glyph glyph(char32_t c) noexcept;
// A character outside ASCII drawn by GDI into `width_px` x `height_px`: how
// much of each pixel it covers (none: nothing to draw it with).
[[nodiscard]] std::optional<std::vector<u8>> rasterize_unicode(char32_t c, u32 width_px, u32 height_px,
                                                               bool traditional_cjk);

// How a panel is drawn: the scale of its pixels, and its spacing before
// scaling.
struct Look {
  f32 scale = 1.0f;     // pixels of the picture for one before scaling; need not be whole
  u32 margin = 20;      // around the rows, and between the panel's sides and its text
  u32 row = 26;         // a plain row's height
  bool border = true;   // a line around the panel
  // The settings menu's, at a whole scale.
  [[nodiscard]] static Look menu(u32 scale) noexcept;
  // The corner panel's: closer set, with no line around it.
  [[nodiscard]] static Look corner(f32 scale) noexcept;
  // A length before scaling, in the picture's pixels.
  [[nodiscard]] u32 px(u32 v) const noexcept;
  bool operator==(const Look&) const = default;
};

[[nodiscard]] std::array<u8, 3> tone(Tone tone) noexcept;
[[nodiscard]] u32 row_height(const Band& band, const Look& look) noexcept;
// The panel's size in pixels before scaling.
[[nodiscard]] std::pair<u32, u32> size(const Panel& panel, const Look& look) noexcept;
// The largest whole scale at which the menu's panel fits the output, from
// one for each 1080 rows of it; 0 if it does not fit at 1.
[[nodiscard]] u32 scale(const Panel& panel, u32 width, u32 height) noexcept;

// A panel drawn: `width` x `height` pixels, RGB, rows top to bottom.
struct Picture {
  u32 width = 0;
  u32 height = 0;
  std::vector<std::array<u8, 3>> pixels;
  // A painted picture's own pixels with their alpha.
  std::optional<std::vector<std::array<u8, 4>>> rgba;
};

// Draws `panel` as `look` has it; `traditional_cjk`: the language is zh-TW.
[[nodiscard]] Picture raster(const Panel& panel, Look look, bool traditional_cjk = false);

// How a back buffer's texel is laid out.
enum class Texel : u8 { Rgba8, Bgra8, Rgb10a2, Rgba16f /* four half floats; the colours are made linear */ };
[[nodiscard]] usize texel_bytes(Texel texel) noexcept;
[[nodiscard]] std::optional<Texel> texel_of(u32 format) noexcept;
// An f32 in [0, 1] as an IEEE half (normal values and zero only).
[[nodiscard]] u16 half(f32 v) noexcept;
// Writes `picture` into `to`, rows `pitch` bytes apart, as `texel`s: `to`
// is writable for `pitch * picture.height` bytes, `pitch` at least
// `picture.width * texel_bytes(texel)`.
void encode(const Picture& picture, Texel texel, u8* to, usize pitch);

// `picture` made `fx` as wide and `fy` as high, each pixel the mean of what
// it covers.
[[nodiscard]] Picture squeeze(Picture picture, f32 fx, f32 fy);
// How much narrower (or lower) a panel is drawn on an output `width` x
// `height` whose viewport that keeps the aspect is `viewport` wide and high
// (none: the window has the buffer's shape), in 4096ths.
[[nodiscard]] std::pair<u32, u32> squeeze_of(u32 width, u32 height, std::optional<std::pair<f32, f32>> viewport) noexcept;
// The scale the corner's panel is drawn at for a monitor of `dpi` and a
// window `client_height` high showing a back buffer `back_height` high.
[[nodiscard]] f32 corner_scale_of(u32 dpi, u32 client_height, u32 back_height) noexcept;

// The blend pass's shaders (HLSL; `corner` and `shade`).
[[nodiscard]] std::string_view blend_source() noexcept;
// The blend pass's eight root constants.
[[nodiscard]] std::array<u32, 8> blend_words(u32 format, bool hdr, f32 paper_white, std::pair<u32, u32> at, u32 pitch,
                                             std::pair<u32, u32> size) noexcept;

// For tests: nothing shown, nothing drawn, the numbering from the start.
void reset();
// For tests: the panel at a place (0: the middle, 1: the corner, 2: the
// top) and its number, if one was ever put there.
[[nodiscard]] std::optional<std::pair<u64, std::optional<Panel>>> at_place(usize place);

}  // namespace detail

}  // namespace larp::gpu::overlay
