// The performance panel (F9) and what the settings say of the panels (port
// of larp-gpu overlay/perf.rs, overlay/panels.rs and overlay/painted*).
//
// F9 goes round three sizes: off, small (one line painted with the system's
// fonts over the frame: the title's rate, frame generation's, the frame time
// and the 1% low) and medium (a panel of text in the corner: the rate, the
// frames' times as a graph, the lows, the card's last second, memory by the
// layer's pools, the pipelines). LARP_PERF_OVERLAY chooses the size at the
// start.
//
// The frame generators, `hostmem`, `cardmem` and the host's memory queries
// go through present::PresentHooks.
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/core/base.h"
#include "larp/gpu/overlay.h"

namespace larp::gpu::overlay {

namespace panels {

// A part of a panel the settings can leave out.
enum class Part : u8 { SmallDetail = 0 };
// The parts and the settings' keys (LARP_<KEY> in the environment).
inline constexpr std::array<std::pair<Part, std::string_view>, 1> kParts = {{{Part::SmallDetail, "panel_small_detail"}}};

// The backgrounds of the small panel by name: the colour at each corner
// (top left, top right, bottom left, bottom right).
using Corners = std::array<std::array<f32, 3>, 4>;
inline constexpr std::array<std::pair<std::string_view, Corners>, 10> kColours = {{
    {"black", {{{0.0f, 0.0f, 0.0f}, {22.0f, 22.0f, 26.0f}, {0.0f, 0.0f, 0.0f}, {8.0f, 8.0f, 10.0f}}}},
    {"plum", {{{90.0f, 46.0f, 99.0f}, {146.0f, 77.0f, 138.0f}, {69.0f, 36.0f, 86.0f}, {91.0f, 37.0f, 101.0f}}}},
    {"graphite", {{{38.0f, 40.0f, 44.0f}, {62.0f, 65.0f, 70.0f}, {30.0f, 32.0f, 35.0f}, {44.0f, 46.0f, 50.0f}}}},
    {"navy", {{{14.0f, 24.0f, 58.0f}, {32.0f, 52.0f, 104.0f}, {10.0f, 18.0f, 44.0f}, {18.0f, 30.0f, 70.0f}}}},
    {"petrol", {{{8.0f, 50.0f, 60.0f}, {18.0f, 88.0f, 100.0f}, {6.0f, 38.0f, 46.0f}, {10.0f, 58.0f, 68.0f}}}},
    {"forest", {{{16.0f, 52.0f, 30.0f}, {34.0f, 90.0f, 52.0f}, {12.0f, 40.0f, 22.0f}, {20.0f, 58.0f, 34.0f}}}},
    {"wine", {{{76.0f, 14.0f, 30.0f}, {124.0f, 30.0f, 52.0f}, {58.0f, 10.0f, 22.0f}, {86.0f, 18.0f, 34.0f}}}},
    {"violet", {{{52.0f, 26.0f, 96.0f}, {90.0f, 52.0f, 150.0f}, {40.0f, 18.0f, 76.0f}, {60.0f, 30.0f, 106.0f}}}},
    {"brown", {{{64.0f, 40.0f, 22.0f}, {104.0f, 70.0f, 42.0f}, {50.0f, 30.0f, 16.0f}, {72.0f, 46.0f, 26.0f}}}},
    {"midnight", {{{10.0f, 12.0f, 30.0f}, {26.0f, 30.0f, 64.0f}, {6.0f, 8.0f, 22.0f}, {14.0f, 16.0f, 38.0f}}}},
}};

// The small panel's background (LARP_PANEL_COLOR; black where it names none).
[[nodiscard]] Corners background();
// Whether `part` is shown (LARP_<KEY> of 0, off or false leaves it out).
[[nodiscard]] bool shows(Part part);
// The corner's sides: at the right, at the bottom (LARP_PANEL_CORNER).
[[nodiscard]] std::pair<bool, bool> sides();
// How solid the small panel's background is, 0 to 1 (LARP_PANEL_OPACITY, a
// percentage; 50 where it is no number).
[[nodiscard]] f32 opacity();
// The small panel's scale, 0.5 to 2 (LARP_PANEL_SCALE, a percentage).
[[nodiscard]] f32 scale();
// A setting changed while running: false if `key` is none of the panels'.
bool set(std::string_view key, std::string_view value);
// Where a picture of `size` stands on an output, `margin` from the edges of
// the corner chosen.
[[nodiscard]] std::pair<u32, u32> place(std::pair<u32, u32> size, std::pair<u32, u32> output, u32 margin);

namespace detail {
[[nodiscard]] u8 corner_of(std::string_view value) noexcept;
[[nodiscard]] u8 opacity_of(std::string_view value) noexcept;
[[nodiscard]] u8 scale_of(std::string_view value) noexcept;
[[nodiscard]] bool off(std::string_view value) noexcept;
[[nodiscard]] std::pair<u32, u32> place_at(std::pair<u32, u32> size, std::pair<u32, u32> output, u32 margin, bool right,
                                           bool bottom) noexcept;
// For tests: every setting as not read yet.
void reset();
}  // namespace detail

}  // namespace panels

namespace perf {

enum class Size : u8 { Off = 0, Small = 1, Medium = 2 };
// The size after `n` presses from off.
[[nodiscard]] Size size_of(u32 n) noexcept;

// The panel's size now.
[[nodiscard]] Size size();
// F9 as the window sees it: a press (not a hold) goes to the next size.
void key(bool held);
// The next size.
void toggle();
// The size the settings ask for.
void set_size(Size size);

// A present was made (counted for the rate frame generation shows).
void presented() noexcept;
// The card's last second, from the frame line: how busy it was in percent
// (none: not known) and the megabytes copied a frame.
void second(std::optional<f64> busy_percent, f64 copied_mb) noexcept;
// A frame of the title's was presented: the panel shown is brought up to
// date (and F9 polled).
void frame();

// The slowest hundredth and the slowest thousandth of `times` (ms), each as
// the mean of those frames' times (at least one frame), and the longest;
// none under 100 frames.
[[nodiscard]] std::optional<std::array<f32, 3>> frame_lows(std::span<const f32> times);

namespace detail {

// Frame generation as the panel names it: the frames shown for each of the
// title's (0: none), the generator's name, whether it is AMD's, whether
// Streamline presents the generated frames itself.
struct Generation {
  u32 times = 0;
  std::string name;
  bool amd = false;
  bool streamline = false;
};
[[nodiscard]] Generation generation();

// LARP_PERF_OVERLAY's size.
[[nodiscard]] Size start_size(std::string_view value);
// "<rate> fps <time> ms" of a frame time.
[[nodiscard]] std::string rate_and_time(f32 ms);
// A size in GB with one decimal from 1 GB on, in whole MB below.
[[nodiscard]] std::string size_text(u64 bytes);

// What the medium panel is made of.
struct Pool {
  usize pool = 0;  // hostmem::Pool's number
  std::string name;
  u64 bytes = 0;
};
struct Memory {
  // The process's committed private memory.
  u64 commit = 0;
  // The card's own memory and the PC's shared with it: budget and use
  // (none: no adapter to ask).
  std::optional<std::array<std::array<u64, 4>, 2>> groups;
  // cardmem's target (none: the budget).
  std::optional<u64> target;
  // hostmem's account of the card: the pools with bytes, largest first, the
  // heaps' free space and the total.
  std::vector<Pool> pools;
  u64 free = 0;
  u64 total = 0;
};
struct Sample {
  // The frames' times in ms, oldest first (the graph's), and the last
  // minute's.
  std::vector<f32> times;
  std::vector<f32> minute;
  Generation generation;
  // The presents counted at the first and the last of the samples kept and
  // the seconds between them (none: fewer than two, or no time between).
  std::optional<std::pair<u64, f64>> presents;
  // The card's last second (NaN: not known).
  f32 busy = 0.0f;
  f32 copied = 0.0f;
  Memory memory;
  std::array<u64, 4> pipelines{};
};
// The medium panel of a sample, 30 columns wide before its fit.
[[nodiscard]] Panel medium_panel(const Sample& sample);

// The small panel's figures (Neo RR rr/0343, 0344, 0350, 0368).
struct Snapshot {
  f64 fps = 0;
  f64 frame_ms = 0;
  f64 low1_fps = 0;
  u32 generation_times = 0;
  bool generation_amd = false;
  f64 screen_fps = 0;
  bool counted = false;
  u32 height = 0;
  u64 vram_used = 0;
  u64 vram_budget = 0;
  bool dlss_active = false;
  bool dlss_rr = false;
  u32 dlss_preset = 0;
  i32 dlss_quality = 0;
};
// The small panel's parts for a snapshot: text, weight (600: a figure) and
// colour, and the gap in front of each.
struct SmallPart {
  std::string text;
  i32 weight = 400;
  std::array<u8, 3> colour{};
  f32 gap = 0.0f;
  bool operator==(const SmallPart&) const = default;
};
[[nodiscard]] std::vector<SmallPart> small_parts(const Snapshot& s, bool detail);
// The small panel's scale for an output `height` high.
[[nodiscard]] f32 small_scale(u32 height) noexcept;
// A picture's premultiplied pixels (RGBA bytes, `w` a row) given the
// background of the menu's colour under them, `strength` of it at each row.
void shade(std::span<u8> px, u32 w, const panels::Corners& colour, f32 strength);
// Premultiplied pixels as straight ones.
[[nodiscard]] std::vector<std::array<u8, 4>> straight(std::span<const u8> px);
// The rates of a snapshot: `frames` of the title's and `presents` over
// `secs`, the minute's lows.
[[nodiscard]] Snapshot snapshot_of(u32 frames, u64 presents, f64 secs, std::span<const f32> minute, const Generation& g,
                                   u32 height);
// The small panel painted (premultiplied RGBA, its width and height).
struct Canvas {
  u32 w = 0;
  u32 h = 0;
  std::vector<u8> px;
};
[[nodiscard]] Canvas paint_small(const Snapshot& s, u32 height);

// For tests: off, nothing sampled, the size as not read yet.
void reset();

}  // namespace detail

}  // namespace perf

// Painted F10 settings menu (Neo RR rr/0345, 0350, 0364).
struct MenuRow {
  std::string label;
  std::string value;
  std::string when;
  std::vector<std::string> choices;
  i32 chosen = -1;
  bool selected = false;
  bool editing = false;
  bool locked = false;
  u8 when_tone = 0;
};

struct MenuView {
  std::vector<std::string> tabs;
  usize tab = 0;
  std::vector<MenuRow> rows;
  usize first = 0;
  usize total = 0;
  usize at = 0;
  std::string page_about;
  std::string label;
  std::string about;
  std::string effect;
  u8 effect_tone = 0;
  std::string def;
  std::string key;
  std::string status;
  std::string hints;
};

void show_menu(MenuView view);
void show_pipeline_progress(std::string_view title, u64 made, u64 of, bool holding);
void hide_pipeline_progress();
void show_weather_toast(std::string_view title, std::string_view detail);

}  // namespace larp::gpu::overlay
