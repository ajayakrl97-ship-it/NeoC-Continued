// What the settings menu over the game takes from the program
// (larp/hle/settings_menu.h `Host`): the GPU layer's panel in the middle of
// the output and its options' status lines, with `LARP_RUST_GPU` the Rust
// layer's behind its C interface (larp/ffi/gpu_rust.h, gpu_rust_runtime.h),
// and the title's first-person view (hooks.h). Without the Rust layer the
// menu has no panel to draw on: it still takes the input and writes the
// file.
#include "menu_host.h"

#include <string>
#include <vector>

#include "hooks.h"
#include "larp/hle/settings_menu.h"

#if defined(LARP_GPU_LAYER)
#include "larp/ffi/gpu_rust.h"
#include "larp/ffi/gpu_rust_runtime.h"
#include "layer_cpp.h"
#endif

namespace larp::app {

namespace {

namespace menu = hle::settings::menu;

#if defined(LARP_GPU_LAYER)

// overlay::show: the rows and spans as the C interface takes them. The
// layer copies the texts.
void show(const menu::Panel& panel) {
  std::vector<std::vector<larp_rs_overlay_span_t>> spans(panel.rows.size());
  std::vector<larp_rs_overlay_row_t> rows(panel.rows.size());
  for (usize i = 0; i < panel.rows.size(); ++i) {
    const menu::Row& row = panel.rows[i];
    spans[i].reserve(row.spans.size());
    for (const menu::Span& span : row.spans)
      spans[i].push_back(larp_rs_overlay_span_t{
          .text = reinterpret_cast<const uint8_t*>(span.text.data()),
          .len = span.text.size(),
          .column = span.column,
          // menu::Tone and menu::Band are numbered as the interface's.
          .tone = static_cast<uint8_t>(span.tone),
      });
    rows[i] = larp_rs_overlay_row_t{
        .spans = spans[i].data(), .count = spans[i].size(), .band = static_cast<uint8_t>(row.band)};
  }
  LARP_RS(overlay_show)(panel.columns, rows.data(), rows.size());
}

void hide() { LARP_RS(overlay_hide)(); }

// Painted F10 menu (Neo RR rr/0345, 0350, 0364), supported on both Rust and C++ GPU layers.
larp_rs_text_t text_of(const std::string& s) {
  return larp_rs_text_t{.text = reinterpret_cast<const uint8_t*>(s.data()), .len = s.size()};
}

void show_view(const menu::View& v) {
  std::vector<larp_rs_text_t> tabs;
  for (const std::string& t : v.tabs) tabs.push_back(text_of(t));
  std::vector<std::vector<larp_rs_text_t>> choices(v.rows.size());
  std::vector<larp_rs_menu_row_t> rows(v.rows.size());
  for (usize i = 0; i < v.rows.size(); ++i) {
    const menu::ViewRow& r = v.rows[i];
    for (const std::string& c : r.choices) choices[i].push_back(text_of(c));
    rows[i] = larp_rs_menu_row_t{.label = text_of(r.label),
                                 .value = text_of(r.value),
                                 .when = text_of(r.when),
                                 .choices = choices[i].data(),
                                 .choice_count = choices[i].size(),
                                 .chosen = r.chosen,
                                 .selected = r.selected,
                                 .editing = r.editing,
                                 .locked = r.locked,
                                 .when_tone = r.when_tone};
  }
  const larp_rs_menu_t m{.tabs = tabs.data(),
                         .tab_count = tabs.size(),
                         .tab = v.tab,
                         .rows = rows.data(),
                         .row_count = rows.size(),
                         .first = v.first,
                         .total = v.total,
                         .at = v.at,
                         .page_about = text_of(v.page_about),
                         .label = text_of(v.label),
                         .about = text_of(v.about),
                         .effect = text_of(v.effect),
                         .effect_tone = v.effect_tone,
                         .def = text_of(v.def),
                         .key = text_of(v.key),
                         .status = text_of(v.status),
                         .hints = text_of(v.hints)};
  LARP_RS(menu_show)(&m);
}

// settings.rs `ours_status`: the layer's line for one of its own options.
std::string status(game::settings::Target::Tag target) {
  using Tag = game::settings::Target::Tag;
  u32 which = 0;
  switch (target) {
    case Tag::Reflex: which = 0; break;
    case Tag::Upscaler:
    case Tag::UpscalerScale: which = 1; break;
    case Tag::FrameGeneration:
    case Tag::FrameGenerator: which = 2; break;
    case Tag::Sharpening: which = 3; break;
    case Tag::TextureDetail: which = 4; break;
    default: return {};
  }
  std::string text(512, '\0');
  const usize len = LARP_RS(status)(which, reinterpret_cast<uint8_t*>(text.data()), text.size());
  if (len > text.size()) {
    text.resize(len);
    (void)LARP_RS(status)(which, reinterpret_cast<uint8_t*>(text.data()), text.size());
  }
  text.resize(len);
  return text;
}

bool upscaler_live() { return LARP_RS(dlss_live)(); }

#endif  // LARP_RUST_GPU

}  // namespace

void install_menu_host() {
  menu::Host host;
#if defined(LARP_GPU_LAYER)
  host.show = &show;
  host.hide = &hide;
  host.show_view = &show_view;
  host.status = &status;
  host.upscaler_live = &upscaler_live;
#endif
  host.first_person_set = &title_hooks::first_person_set;
  host.first_person_on = &title_hooks::first_person_on;
  menu::set_host(host);
}

}  // namespace larp::app
