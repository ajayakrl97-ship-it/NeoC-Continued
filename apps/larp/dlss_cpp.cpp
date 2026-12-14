// The Neo RR project's C++ DLSS module: step 1 the input audit, step 2 the camera-cut detector
// (dlss_cpp.h).
//
// Layout of the title's dispatch description (FidelityFX API 3.1, `ffxDispatchDescUpscale`, as the
// Rust layer's dlss.rs reads it): header type at 0x00, command list 0x10, colour 0x18, depth 0x48,
// motion vectors 0x78, exposure 0xA8, reactive 0xD8, transparency and composition 0x108, output
// 0x138 (each an `FfxApiResource` of 0x30 bytes whose first field is the resource pointer), jitter
// 0x168, motion-vector scale 0x170, render size 0x178, upscale size 0x180, sharpening on 0x188,
// sharpness 0x18C, frame time 0x190, pre-exposure 0x194, reset 0x198, near 0x19C, far 0x1A0,
// vertical field of view 0x1A4, view-space metres 0x1A8, flags 0x1AC.
#include "dlss_cpp.h"

#include "layer.h"
#include "rr_cpp.h"

#include "larp/hle/modules/gameinput/script.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace larp::app::dlss_cpp {
namespace {

using Dispatch = uint32_t (*)(void** context, const uint8_t* desc);

constexpr uint64_t kDispatchUpscale = 0x0001'0001;
// `ffxDispatchDescUpscale`'s size: the flags at 0x1AC are its last field.
constexpr size_t kDescSize = 0x1B0;
constexpr size_t kReset = 0x198;

Dispatch g_rust = nullptr;

template <class T>
T rd(const uint8_t* desc, size_t offset) {
  T v;
  std::memcpy(&v, desc + offset, sizeof v);
  return v;
}

struct Range {
  float lo = std::numeric_limits<float>::infinity();
  float hi = -std::numeric_limits<float>::infinity();
  uint64_t bad = 0;  // NaN or infinite values seen
  void add(float v) {
    if (!std::isfinite(v)) {
      ++bad;
      return;
    }
    lo = std::min(lo, v);
    hi = std::max(hi, v);
  }
  [[nodiscard]] std::string text() const {
    std::string s = lo > hi ? std::string("-") : std::format("{:.4g}..{:.4g}", lo, hi);
    if (bad != 0) s += std::format(" ({} not finite)", bad);
    return s;
  }
};

struct Window {
  uint64_t dispatches = 0;
  uint64_t resets = 0;
  uint64_t exposure = 0;
  uint64_t reactive = 0;
  uint64_t transparency = 0;
  uint64_t sharpen_on = 0;
  Range jitter_x, jitter_y, scale_x, scale_y, pre_exposure, frame_ms, sharpness;
  Range near_plane, far_plane, fov, metres;
  uint32_t flags_or = 0;
  uint32_t flags_and = ~0u;
  uint32_t render[2] = {};
  uint32_t upscale[2] = {};
  // Jitter sequence: how many dispatches since the jitter last repeated its first value.
  float first_jitter[2] = {};
  uint64_t period = 0;
  // The cut detector: cuts found, how many of them the title reset as well, and dispatches whose
  // camera could not be read (no record, or not the one the dispatch was made from).
  uint64_t cuts = 0;
  uint64_t cuts_title_reset = 0;
  uint64_t no_camera = 0;
  // The camera's largest move and turn in one frame that was not a cut, to show how close play came.
  float top_move = 0.0f;
  float top_turn_cos = 1.0f;
};

std::mutex g_mutex;
Window g_window;
std::chrono::steady_clock::time_point g_since = std::chrono::steady_clock::now();
bool g_first = true;
uint64_t g_total = 0;
float g_jitter0[2] = {};
uint64_t g_jitter0_at = 0;
uint64_t g_last_period = 0;


bool off(const char* v) { return v != nullptr && (v[0] == '0' || std::string(v) == "off"); }

bool audit_on() {
  static const bool on = !off(std::getenv("LARP_NEO_DLSS_AUDIT"));
  return on;
}

enum class Cuts : uint8_t { Off, Log, Reset };

Cuts cut_mode() {
  static const Cuts mode = [] {
    const char* v = std::getenv("LARP_NEO_DLSS_CUTS");
    if (off(v)) return Cuts::Off;
    if (v != nullptr && std::string(v) == "log") return Cuts::Log;
    return Cuts::Reset;
  }();
  return mode;
}

float env_float(const char* name, float fallback) {
  const char* v = std::getenv(name);
  if (v == nullptr) return fallback;
  char* end = nullptr;
  const float f = std::strtof(v, &end);
  return end != v && std::isfinite(f) && f > 0.0f ? f : fallback;
}

void say(const std::string& line) {
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
}

// ---- the camera-cut detector ----------------------------------------------------------------------

std::atomic<bool (*)(layer::Camera*)> g_camera_source{nullptr};

struct Pose {
  float at[3];       // position in the world (metres)
  float forward[3];  // where the camera looks: minus its back axis
  float fov;         // vertical, radians
};

// The cut detector's state, under g_mutex.
struct CutState {
  bool have = false;   // `last` is the camera of the dispatch just before
  Pose last{};
  float pace = 0.0f;   // smoothed distance the camera moves per frame, metres
  uint64_t total = 0;  // cuts since the start
};
CutState g_cut;

float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// The camera the dispatch was made from, as dlssfg's `View::of` accepts one: finite, its axes of
// length one and at right angles, and its field of view the one the dispatch names (else the record
// read is some other view's, such as a reflection's or a shadow's).
bool pose(const uint8_t* desc, Pose* out) {
  const auto source = g_camera_source.load(std::memory_order_acquire);
  if (source == nullptr) return false;
  layer::Camera c{};
  if (!source(&c)) return false;
  const float* right = c.matrix[0];
  const float* up = c.matrix[1];
  const float* back = c.matrix[2];
  const float* at = c.matrix[3];
  for (int r = 0; r < 4; ++r)
    for (int k = 0; k < 3; ++k)
      if (!std::isfinite(c.matrix[r][k])) return false;
  const auto unit = [](const float* a) { return std::fabs(dot3(a, a) - 1.0f) < 0.02f; };
  const auto square = [](const float* a, const float* b) { return std::fabs(dot3(a, b)) < 0.02f; };
  if (!(unit(right) && unit(up) && unit(back) && square(right, up) && square(up, back) && square(back, right)))
    return false;
  const float fov = c.fov_degrees * (3.14159265f / 180.0f);
  const float desc_fov = rd<float>(desc, 0x1A4);
  if (!(fov > 0.01f && fov < 3.1f) || std::fabs(fov - desc_fov) > 1e-3f * std::max(fov, desc_fov)) return false;
  *out = Pose{{at[0], at[1], at[2]}, {-back[0], -back[1], -back[2]}, fov};
  return true;
}

// Whether the camera of this dispatch is a cut from the one before; logs it. Under g_mutex.
bool cut(const uint8_t* desc, Window& w) {
  static const float metres = env_float("LARP_NEO_DLSS_CUT_METRES", 12.0f);
  static const float degrees = env_float("LARP_NEO_DLSS_CUT_DEGREES", 50.0f);
  static const float min_cos = std::cos(degrees * (3.14159265f / 180.0f));
  Pose now{};
  if (!pose(desc, &now)) {
    ++w.no_camera;
    g_cut.have = false;  // a gap: the next camera is not compared across it
    return false;
  }
  CutState& s = g_cut;
  const bool had = s.have;
  const Pose before = s.last;
  s.last = now;
  s.have = true;
  if (!had) return false;
  const float d[3] = {now.at[0] - before.at[0], now.at[1] - before.at[1], now.at[2] - before.at[2]};
  const float moved = std::sqrt(dot3(d, d));
  const float turned_cos = std::clamp(dot3(now.forward, before.forward), -1.0f, 1.0f);
  const float fov_ratio = std::max(now.fov, before.fov) / std::min(now.fov, before.fov);
  // A jump: past the fixed distance, or, at walking or driving pace, eight times the camera's own
  // pace and at least 3 m (a 250 km/h car moves 2.3 m in a 30 fps frame).
  const bool jumped = moved > metres || (moved > 3.0f && s.pace > 0.0f && moved > 8.0f * s.pace);
  const bool turned = turned_cos < min_cos;
  const bool zoomed = fov_ratio > 1.25f;  // aiming zooms ease over several frames
  if (!(jumped || turned || zoomed)) {
    w.top_move = std::max(w.top_move, moved);
    w.top_turn_cos = std::min(w.top_turn_cos, turned_cos);
    s.pace = s.pace == 0.0f ? moved : s.pace * 0.9f + moved * 0.1f;
    return false;
  }
  const bool title_reset = rd<uint8_t>(desc, kReset) != 0;
  ++s.total;
  ++w.cuts;
  w.cuts_title_reset += title_reset;
  std::string why;
  if (jumped) why += std::format(" moved {:.1f} m (pace {:.2f} m/frame)", moved, s.pace);
  if (turned) why += std::format(" turned {:.0f} deg", std::acos(turned_cos) * (180.0f / 3.14159265f));
  if (zoomed) why += std::format(" fov {:.1f} -> {:.1f} deg", before.fov * (180.0f / 3.14159265f),
                                now.fov * (180.0f / 3.14159265f));
  say(std::format("dlss-cut       #{} at dispatch {}:{}; title reset {}; {}", s.total, g_total, why,
                  title_reset ? "yes" : "no",
                  cut_mode() == Cuts::Reset ? (title_reset ? "nothing to add" : "reset set") : "logged only"));
  // The pace does not carry across a cut: the new shot's camera sets its own.
  s.pace = 0.0f;
  return true;
}

// Test runs (TEST-RUN.cmd, test.env): `LARP_NEO_EXIT_AFTER=<seconds>` ends the process that long after the
// first upscale dispatch (the first frame in the world), so a run nobody plays ends by itself with its log
// and captures written. Steady-clock milliseconds of that first dispatch; 0 until then.
std::atomic<int64_t> g_first_dispatch_ms{0};

int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void start_exit_timer() {
  const char* v = std::getenv("LARP_NEO_EXIT_AFTER");
  if (v == nullptr) return;
  const long seconds = std::strtol(v, nullptr, 10);
  if (seconds <= 0) return;
  std::thread([seconds] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      const int64_t first = g_first_dispatch_ms.load();
      if (first != 0 && now_ms() - first >= seconds * 1000) break;
    }
    say(std::format("dlss-audit     test run over: {} s in the world (LARP_NEO_EXIT_AFTER), ending the process",
                    seconds));
    std::fflush(nullptr);
#if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), 0);
#else
    std::_Exit(0);
#endif
  }).detach();
  say(std::format("dlss-audit     test run: the process ends {} s after the first frame in the world", seconds));
}

void report(const Window& w, double seconds) {
  const auto share = [&](uint64_t n) { return std::format("{}/{}", n, w.dispatches); };
  say(std::format(
      "dlss-audit     {:.1f} s: {} dispatches, {} resets; render {}x{} -> {}x{}; jitter x {} y {} (repeats every {} "
      "frames); mv scale x {} y {}; pre-exposure {}; frame ms {}",
      seconds, w.dispatches, w.resets, w.render[0], w.render[1], w.upscale[0], w.upscale[1], w.jitter_x.text(),
      w.jitter_y.text(), g_last_period, w.scale_x.text(), w.scale_y.text(), w.pre_exposure.text(), w.frame_ms.text()));
  say(std::format(
      "dlss-audit     inputs: exposure texture {}, reactive mask {}, transparency/composition mask {}; camera near {} "
      "far {} vfov {} metres {}; flags or {:#x} and {:#x}; title sharpening {} amount {}",
      share(w.exposure), share(w.reactive), share(w.transparency), w.near_plane.text(), w.far_plane.text(),
      w.fov.text(), w.metres.text(), w.flags_or, w.flags_and, share(w.sharpen_on), w.sharpness.text()));
  if (cut_mode() != Cuts::Off) {
    say(std::format("dlss-audit     cuts: {} found ({} the title reset too, {} total); camera not read {}; most in "
                    "one frame without a cut: moved {:.2f} m ({:.0f} km/h at 30 fps), turned {:.1f} deg",
                    w.cuts, w.cuts_title_reset, g_cut.total, share(w.no_camera), w.top_move, w.top_move * 30.0f * 3.6f,
                    std::acos(std::clamp(w.top_turn_cos, -1.0f, 1.0f)) * (180.0f / 3.14159265f)));
  }
}

// Adds the dispatch to the window. Under g_mutex, g_total already counting it.
void audit(const uint8_t* desc) {
  const auto resource = [&](size_t offset) { return rd<uint64_t>(desc, offset) != 0; };
  const float jx = rd<float>(desc, 0x168), jy = rd<float>(desc, 0x16C);
  Window& w = g_window;
  w.resets += rd<uint8_t>(desc, 0x198) != 0;
  w.exposure += resource(0xA8);
  w.reactive += resource(0xD8);
  w.transparency += resource(0x108);
  w.sharpen_on += rd<uint8_t>(desc, 0x188) != 0;
  w.jitter_x.add(jx);
  w.jitter_y.add(jy);
  w.scale_x.add(rd<float>(desc, 0x170));
  w.scale_y.add(rd<float>(desc, 0x174));
  w.pre_exposure.add(rd<float>(desc, 0x194));
  w.frame_ms.add(rd<float>(desc, 0x190));
  w.sharpness.add(rd<float>(desc, 0x18C));
  w.near_plane.add(rd<float>(desc, 0x19C));
  w.far_plane.add(rd<float>(desc, 0x1A0));
  w.fov.add(rd<float>(desc, 0x1A4));
  w.metres.add(rd<float>(desc, 0x1A8));
  const uint32_t flags = rd<uint32_t>(desc, 0x1AC);
  w.flags_or |= flags;
  w.flags_and &= flags;
  w.render[0] = rd<uint32_t>(desc, 0x178);
  w.render[1] = rd<uint32_t>(desc, 0x17C);
  w.upscale[0] = rd<uint32_t>(desc, 0x180);
  w.upscale[1] = rd<uint32_t>(desc, 0x184);
  // The jitter sequence's length: frames until the first offset comes back.
  if (g_jitter0_at == 0) {
    g_jitter0[0] = jx;
    g_jitter0[1] = jy;
    g_jitter0_at = g_total;
  } else if (jx == g_jitter0[0] && jy == g_jitter0[1]) {
    g_last_period = g_total - g_jitter0_at;
    g_jitter0_at = g_total;
  }
  if (g_first) {
    g_first = false;
    say(std::format(
        "dlss-audit     first upscale dispatch: render {}x{} -> {}x{}, jitter {} {}, mv scale {} {}, pre-exposure {}, "
        "near {} far {} vfov {}, flags {:#x}, exposure {} reactive {} transparency {}",
        w.render[0], w.render[1], w.upscale[0], w.upscale[1], jx, jy, rd<float>(desc, 0x170),
        rd<float>(desc, 0x174), rd<float>(desc, 0x194), rd<float>(desc, 0x19C), rd<float>(desc, 0x1A0),
        rd<float>(desc, 0x1A4), flags, resource(0xA8), resource(0xD8), resource(0x108)));
  }
}

// The title's upscale dispatch with its reset set, for a cut the title did not reset: a copy, the
// title's own description left as it is. One per thread; the Rust layer reads it during the call only.
alignas(16) thread_local uint8_t t_reset_desc[kDescSize];

uint32_t wrapped(void** context, const uint8_t* desc) {
  if (desc == nullptr || rd<uint64_t>(desc, 0) != kDispatchUpscale) return g_rust(context, desc);
  if (g_first_dispatch_ms.load(std::memory_order_relaxed) == 0) {
    g_first_dispatch_ms.store(now_ms());
    // Neo RR: input scripts' `w<seconds>` steps and recordings count from here.
    larp::hle::gameinput::script::note_world_now();
  }
  rr_cpp::dispatch_seen(rd<uint64_t>(desc, 0x18), rd<uint64_t>(desc, 0x48), rd<uint64_t>(desc, 0x78),
                        rd<uint32_t>(desc, 0x178), rd<uint32_t>(desc, 0x17C));
  bool set_reset = false;
  {
    std::lock_guard lock(g_mutex);
    ++g_total;
    ++g_window.dispatches;
    if (audit_on()) audit(desc);
    if (cut_mode() != Cuts::Off && cut(desc, g_window)) {
      set_reset = cut_mode() == Cuts::Reset && rd<uint8_t>(desc, kReset) == 0;
    }
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - g_since).count();
    if (seconds >= 5.0) {
      if (audit_on()) report(g_window, seconds);
      g_window = Window{};
      g_since = now;
    }
  }
  if (!set_reset) return g_rust(context, desc);
  std::memcpy(t_reset_desc, desc, kDescSize);
  t_reset_desc[kReset] = 1;
  return g_rust(context, t_reset_desc);
}

}  // namespace

void set_camera_source(bool (*source)(layer::Camera* out)) {
  g_camera_source.store(source, std::memory_order_release);
}

bool read_camera(layer::Camera* out) {
  const auto source = g_camera_source.load(std::memory_order_acquire);
  return source != nullptr && out != nullptr && source(out);
}

uintptr_t wrap_dispatch(uintptr_t rust_dispatch) {
  if (rust_dispatch == 0) return rust_dispatch;
  rr_cpp::start();
  if (!audit_on() && cut_mode() == Cuts::Off && !rr_cpp::enabled()) return rust_dispatch;
  g_rust = reinterpret_cast<Dispatch>(rust_dispatch);
  if (audit_on()) {
    say("dlss-audit     on: every upscale dispatch is logged every 5 s (LARP_NEO_DLSS_AUDIT=0 turns it off)");
  }
  switch (cut_mode()) {
    case Cuts::Reset:
      say("dlss-cut       on: a camera jump the title does not reset resets DLSS (LARP_NEO_DLSS_CUTS=log only logs, "
          "=0 off)");
      break;
    case Cuts::Log:
      say("dlss-cut       logging only: camera jumps are logged, nothing is reset (LARP_NEO_DLSS_CUTS=log)");
      break;
    case Cuts::Off:
      break;
  }
  start_exit_timer();
  return reinterpret_cast<uintptr_t>(&wrapped);
}

}  // namespace larp::app::dlss_cpp
