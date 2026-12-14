// Port of larp-hle modules/gameinput/sdl.rs.
//
// SDL's video subsystem is not started, so SDL makes no window to show; its
// joystick code makes message-only windows, which no enumeration of windows
// lists.
#include "larp/hle/modules/gameinput/sdl.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <condition_variable>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "larp/core/log.h"
#include "larp/hle/mousehook.h"

#include <windows.h>

namespace larp::hle::gameinput::sdl {

void detail::OpenRetries::keep_listed(std::span<const u32> listed) {
  std::erase_if(pending_, [&](const auto& entry) {
    return std::ranges::find(listed, entry.first) == listed.end();
  });
}

bool detail::OpenRetries::ready(u32 id, Instant now) const {
  const auto it = pending_.find(id);
  return it == pending_.end() || now >= it->second.next;
}

bool detail::OpenRetries::failed(u32 id, Instant now) {
  const auto [it, first] = pending_.try_emplace(id);
  Retry& retry = it->second;
  retry.next = now + retry.delay;
  retry.delay = std::min(retry.delay * 2, std::chrono::milliseconds{4000});
  return first;
}

namespace {

using Clock = std::chrono::steady_clock;

/// The thread's period. XInput is read at each poll (8 ms); a snapshot is at
/// most this much older than SDL's state when a poll reads it.
constexpr std::chrono::milliseconds kTick{1};
/// How long the hub's start waits for SDL to start before it gives up on it.
constexpr std::chrono::seconds kStartWait{10};
/// SDL runs a rumble for a duration; the title, as XInput, sets a speed that
/// holds until the next. A speed is sent for this long and sent again after
/// kRumbleResend (SDL then only moves its end), so it holds until the title
/// changes it, and ends by itself should this thread stop.
constexpr u32 kRumbleHoldMs = 2000;
constexpr std::chrono::seconds kRumbleResend{1};

// SDL3, declared by hand from SDL 3.4's headers (no SDL headers here).
constexpr u32 kSdlInitGamepad = 0x2000;  // SDL_INIT_GAMEPAD
using Gamepad = void*;                   // SDL_Gamepad*

/// SDL's hints for a process that is not SDL's app, set before it starts
/// (`SDL_hints.h`).
struct Hint {
  const char* name;
  const char* value;
};
constexpr Hint kHints[4] = {
    // SDL would set the system timer to 1 ms for the process: the title's
    // timing would then differ with SDL3.dll there or not.
    {"SDL_TIMER_RESOLUTION", "0"},
    // SDL would turn SIGINT and SIGTERM into a quit event nobody here reads.
    {"SDL_NO_SIGNAL_HANDLERS", "1"},
    // The pads are read whatever window has focus, as XInput reads them;
    // focus is the layer's to judge (the keyboard's).
    {"SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1"},
    // The Steam Controllers (the 2026 one: SDL's steam_triton driver, SDL
    // 3.4.x; its trackpads from 3.4.2 on) read natively, without Steam.
    {"SDL_JOYSTICK_HIDAPI_STEAM", "1"},
};

// ------------------------------------------------- the Steam Controller

/// Valve's USB vendor; its product 0x11FF is Steam Input's virtual pad (what
/// a game under Steam sees in place of the real controller).
constexpr u16 kValve = 0x28DE;
constexpr u16 kSteamVirtual = 0x11FF;

/// Whether `vendor`:`product` is a real Steam Controller (any Valve pad but
/// Steam Input's virtual one), read natively by SDL.
constexpr bool native_steam(u16 vendor, u16 product) noexcept { return vendor == kValve && product != kSteamVirtual; }

/// The trackpad that turns the camera (SDL's touchpad 1: the right one, as
/// SDL_hidapi_steam_triton.c sends them).
constexpr int kCameraTouchpad = 1;

/// Mouse counts for a swipe across the whole trackpad at
/// `LARP_TRACKPAD_SENS` 1 (with the direct camera's 0.0015 rad a count,
/// ~1.8 rad, ~100 degrees).
constexpr float kPadCounts = 1200.0f;

/// `LARP_STEAM_NATIVE`: 0 reads a Steam Controller through Steam Input (Steam's layout), anything else
/// (default) natively with SDL's own mapping and the trackpad camera.
bool steam_native() {
  static const bool native = [] {
    char buffer[16];
    const DWORD n = GetEnvironmentVariableA("LARP_STEAM_NATIVE", buffer, sizeof buffer);
    return !(n == 1 && buffer[0] == '0');
  }();
  return native;
}

/// `LARP_TRACKPAD_SENS`: the trackpad camera's speed, 0.05..20, default 1.
float trackpad_sens() {
  static const float sens = [] {
    char buffer[64];
    const DWORD n = GetEnvironmentVariableA("LARP_TRACKPAD_SENS", buffer, sizeof buffer);
    if (n == 0 || n >= sizeof buffer) return 1.0f;
    const float v = std::strtof(buffer, nullptr);
    return std::isfinite(v) && v >= 0.05f && v <= 20.0f ? v : 1.0f;
  }();
  return sens;
}

/// A touch on the camera trackpad as a stick, for where the camera hook is
/// not live (menus, the map, a build without the hook): its distance from
/// the pad's centre, full at kStickRadius of the half width.
constexpr float kStickRadius = 0.8f;
[[nodiscard]] constexpr i16 stick_axis(float from_centre) noexcept {
  float f = from_centre / kStickRadius;
  f = f < -1.0f ? -1.0f : (f > 1.0f ? 1.0f : f);
  return static_cast<i16>(f * 32767.0f);
}

/// The SDL functions used, with their signatures from SDL 3.4's headers.
struct Api {
  int (*get_version)() = nullptr;
  void (*set_main_ready)() = nullptr;
  bool (*set_hint)(const char*, const char*) = nullptr;
  bool (*init)(u32) = nullptr;
  void (*quit)() = nullptr;
  const char* (*get_error)() = nullptr;
  void (*sdl_free)(void*) = nullptr;
  void (*set_joystick_events_enabled)(bool) = nullptr;
  void (*set_gamepad_events_enabled)(bool) = nullptr;
  void (*update_gamepads)() = nullptr;
  u32* (*get_gamepads)(int*) = nullptr;
  Gamepad (*open_gamepad)(u32) = nullptr;
  void (*close_gamepad)(Gamepad) = nullptr;
  bool (*gamepad_connected)(Gamepad) = nullptr;
  const char* (*get_gamepad_name)(Gamepad) = nullptr;
  bool (*get_gamepad_button)(Gamepad, int) = nullptr;
  i16 (*get_gamepad_axis)(Gamepad, int) = nullptr;
  bool (*rumble_gamepad)(Gamepad, u16, u16, u32) = nullptr;
  // Optional (all SDL 3.x has them; a missing one only turns its use off).
  u16 (*get_vendor_for_id)(u32) = nullptr;
  u16 (*get_product_for_id)(u32) = nullptr;
  int (*num_touchpads)(Gamepad) = nullptr;
  bool (*touchpad_finger)(Gamepad, int, int, bool*, float*, float*, float*) = nullptr;

  /// SDL's message for the last error on this thread.
  [[nodiscard]] std::string error() const;
  /// The pads SDL lists now, in the order they connected; nullopt when SDL
  /// fails to say.
  [[nodiscard]] std::optional<std::vector<u32>> gamepads() const;
};

/// A C string of SDL's, or "" for none.
std::string text(const char* s) { return s == nullptr ? std::string() : std::string(s); }

std::string Api::error() const { return text(get_error()); }

std::optional<std::vector<u32>> Api::gamepads() const {
  int count = 0;
  u32* list = get_gamepads(&count);
  if (list == nullptr) return std::nullopt;
  // SDL's array of `count` ids, freed with SDL_free.
  std::vector<u32> ids(list, list + (count > 0 ? count : 0));
  sdl_free(list);
  return ids;
}

template <class F>
bool find(HMODULE module, const char* name, F*& out) {
  out = reinterpret_cast<F*>(GetProcAddress(module, name));
  return out != nullptr;
}

/// The executable's folder.
std::optional<Path> exe_folder(DWORD& error) {
  std::wstring buffer(260, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0) {
      error = GetLastError();
      return std::nullopt;
    }
    if (n < buffer.size()) {
      buffer.resize(n);
      return Path(buffer).parent_path();
    }
    buffer.resize(buffer.size() * 2);
  }
}

/// `SDL3.dll` from `LARP_SDL_PATH`'s folder or the executable's, and its path.
std::expected<std::pair<Api, Path>, std::string> load() {
  Path folder;
  if (auto named = env_path(L"LARP_SDL_PATH")) {
    folder = std::move(*named);
  } else {
    DWORD error = 0;
    auto beside = exe_folder(error);
    if (!beside) {
      return std::unexpected(
          std::format("no SDL3.dll: the executable's folder is not known (os error {})", error));
    }
    folder = std::move(*beside);
  }
  const Path path = folder / L"SDL3.dll";
  const HMODULE module = LoadLibraryW(path.c_str());
  if (module == nullptr) {
    const DWORD error = GetLastError();
    return std::unexpected(std::format("SDL3.dll not loaded from {} (os error {}; LARP_SDL_PATH names its folder)",
                                       path_text(path), error));
  }
  Api api;
  const char* missing = nullptr;
#define LARP_SDL_BIND(field, name) \
  if (missing == nullptr && !find(module, name, api.field)) missing = name
  LARP_SDL_BIND(get_version, "SDL_GetVersion");
  LARP_SDL_BIND(set_main_ready, "SDL_SetMainReady");
  LARP_SDL_BIND(set_hint, "SDL_SetHint");
  LARP_SDL_BIND(init, "SDL_Init");
  LARP_SDL_BIND(quit, "SDL_Quit");
  LARP_SDL_BIND(get_error, "SDL_GetError");
  LARP_SDL_BIND(sdl_free, "SDL_free");
  LARP_SDL_BIND(set_joystick_events_enabled, "SDL_SetJoystickEventsEnabled");
  LARP_SDL_BIND(set_gamepad_events_enabled, "SDL_SetGamepadEventsEnabled");
  LARP_SDL_BIND(update_gamepads, "SDL_UpdateGamepads");
  LARP_SDL_BIND(get_gamepads, "SDL_GetGamepads");
  LARP_SDL_BIND(open_gamepad, "SDL_OpenGamepad");
  LARP_SDL_BIND(close_gamepad, "SDL_CloseGamepad");
  LARP_SDL_BIND(gamepad_connected, "SDL_GamepadConnected");
  LARP_SDL_BIND(get_gamepad_name, "SDL_GetGamepadName");
  LARP_SDL_BIND(get_gamepad_button, "SDL_GetGamepadButton");
  LARP_SDL_BIND(get_gamepad_axis, "SDL_GetGamepadAxis");
  LARP_SDL_BIND(rumble_gamepad, "SDL_RumbleGamepad");
#undef LARP_SDL_BIND
  (void)find(module, "SDL_GetGamepadVendorForID", api.get_vendor_for_id);
  (void)find(module, "SDL_GetGamepadProductForID", api.get_product_for_id);
  (void)find(module, "SDL_GetNumGamepadTouchpads", api.num_touchpads);
  (void)find(module, "SDL_GetGamepadTouchpadFinger", api.touchpad_finger);
  if (missing != nullptr) return std::unexpected(std::format("{} has no {}", path_text(path), missing));
  return std::pair<Api, Path>{api, path};
}

/// A slot's pad as the poll reads it.
struct Snapshot {
  PadState state;
  /// What is down, in Packets' layout.
  u32 down = 0;
  /// The changes of the slot's state the thread has seen.
  u32 changes = 0;
};

using Speeds = std::pair<u16, u16>;

/// Between the thread and the source.
struct Shared {
  std::mutex pads_mutex;
  std::array<std::optional<Snapshot>, PADS> pads{};
  /// The motor speeds the title asked for last per slot (low, high) that the
  /// thread has not sent yet.
  std::mutex rumble_mutex;
  std::array<std::optional<Speeds>, PADS> rumble{};
};

/// The source: SDL's pads, the keyboard as with XInput.
class Sdl final : public Source {
 public:
  explicit Sdl(std::shared_ptr<Shared> shared) noexcept : shared_(std::move(shared)) {}

  std::optional<PadState> pad(usize slot) override {
    std::optional<Snapshot> snapshot;
    {
      std::lock_guard lock(shared_->pads_mutex);
      snapshot = shared_->pads[slot];
    }
    if (!snapshot) {
      packets_.gone(slot);
      return std::nullopt;
    }
    packets_.read(slot, snapshot->changes, snapshot->down, snapshot->state);
    return snapshot->state;
  }

  std::vector<KeyState> keys() override { return host::keys(); }

  /// Leaves the speeds for the thread, which owns SDL.
  Rumbler rumbler() const override {
    return [shared = shared_](usize slot, u16 low, u16 high) {
      std::lock_guard lock(shared->rumble_mutex);
      shared->rumble[slot] = Speeds{low, high};
    };
  }

 private:
  std::shared_ptr<Shared> shared_;
  Packets packets_;
};

/// The start's answer, handed over as an unbuffered channel does: a thread
/// that starts after the wait gave up finds no one to tell, and stops SDL.
struct Started {
  std::mutex mutex;
  std::condition_variable cv;
  std::optional<std::expected<std::string, std::string>> result;
  bool abandoned = false;

  bool send(std::expected<std::string, std::string> r) {
    std::lock_guard lock(mutex);
    if (abandoned) return false;
    result = std::move(r);
    cv.notify_all();
    return true;
  }
};

/// SDL loaded, its hints set and its gamepads started.
std::expected<std::pair<Api, std::string>, std::string> start_sdl() {
  auto loaded = load();
  if (!loaded) return std::unexpected(loaded.error());
  const Api& api = loaded->first;
  // SDL_Init refuses a process whose entry point is not SDL's without it.
  api.set_main_ready();
  for (const Hint& hint : kHints) {
    // LARP_STEAM_NATIVE=0 (Neo RR, 2026-12-14): the Steam Controller through Steam Input (the layout set in
    // Steam applies; no trackpad camera of ours): SDL does not open the real pad, so only Steam's virtual one
    // is listed and nothing is left out.
    const bool steam_hint = std::string_view(hint.name) == "SDL_JOYSTICK_HIDAPI_STEAM";
    api.set_hint(hint.name, steam_hint && !steam_native() ? "0" : hint.value);
  }
  if (!api.init(kSdlInitGamepad)) {
    const std::string why = api.error();
    api.quit();
    return std::unexpected(std::format("SDL's gamepads did not start: {}", why));
  }
  // Nothing reads SDL's events here: the state is read from the pads.
  api.set_joystick_events_enabled(false);
  api.set_gamepad_events_enabled(false);
  const int version = api.get_version();
  std::string what = std::format("SDL {}.{}.{} ({})", version / 1000000, version / 1000 % 1000, version % 1000,
                                 path_text(loaded->second));
  return std::pair<Api, std::string>{api, std::move(what)};
}

Raw read_raw(const Api& api, Gamepad gamepad, bool steam = false) {
  Raw raw;
  raw.buttons = buttons_from([&](int button) {
    // SDL's "touchpad" button on a Steam Controller is the left trackpad's
    // click: not View (as a PlayStation pad's is), it is left alone.
    if (steam && button == 20) return false;
    return api.get_gamepad_button(gamepad, button);
  });
  for (usize axis = 0; axis < AXES; ++axis) raw.axes[axis] = api.get_gamepad_axis(gamepad, static_cast<int>(axis));
  return raw;
}

Snapshot snapshot_of(const Raw& raw, u32 changes) {
  Snapshot s;
  s.state = raw.state();
  s.down = raw.down();
  s.changes = changes;
  return s;
}

/// A pad SDL opened, in a slot.
struct Pad {
  u32 id = 0;
  Gamepad gamepad = nullptr;
  std::string name;
  Raw raw;
  /// A real Steam Controller (native_steam), with the camera trackpad when
  /// SDL gives its touchpads.
  bool steam = false;
  bool trackpad = false;
  /// The camera trackpad's finger as last read: down, where (0..1).
  bool touch = false;
  float touch_x = 0.0f;
  float touch_y = 0.0f;
  /// The speeds being held, and when they were last sent.
  std::optional<std::pair<Speeds, Clock::time_point>> rumble;
};

/// The messages of this thread's windows: any window SDL made on it gets
/// them here, as an app's event loop would give them.
void pump() {
  MSG message{};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
}

/// What the thread keeps across ticks.
struct Thread {
  Api api;
  Shared* shared = nullptr;
  std::array<std::optional<Pad>, PADS> pads{};
  /// Per slot, the changes of its state seen, a pad coming counting as one:
  /// it only rises, whichever pad is in the slot.
  std::array<u32, PADS> changes{};
  detail::OpenRetries retries;
  /// SDL refused a rumble (said once).
  bool rumble_refused = false;
  /// When the trackpad last refreshed the weapon wheel's state.
  Clock::time_point wheel_checked{};

  void tick() {
    pump();
    api.update_gamepads();
    plug();
    read();
    rumble();
  }

  /// Closes the pads that went, opens those that came.
  void plug() {
    auto listed = api.gamepads();
    if (!listed) return;
    // With a real Steam Controller read natively, Steam Input's virtual pad
    // (Steam running) is the same hands twice: it is left out, closed if open.
    if (api.get_vendor_for_id != nullptr && api.get_product_for_id != nullptr) {
      bool native = false;
      for (const u32 id : *listed) native = native || native_steam(api.get_vendor_for_id(id), api.get_product_for_id(id));
      if (native) {
        std::erase_if(*listed, [&](u32 id) {
          return api.get_vendor_for_id(id) == kValve && api.get_product_for_id(id) == kSteamVirtual;
        });
      }
    }
    const auto lists = [&](u32 id) {
      for (const u32 other : *listed) {
        if (other == id) return true;
      }
      return false;
    };
    for (usize slot = 0; slot < PADS; ++slot) {
      if (!pads[slot]) continue;
      Pad& pad = *pads[slot];
      if (lists(pad.id) && api.gamepad_connected(pad.gamepad)) continue;
      LARP_LOG(Info, "gameinput", "host pads: disconnected", log_arg("slot", slot), log_arg("name", pad.name));
      api.close_gamepad(pad.gamepad);
      pads[slot].reset();
      std::lock_guard lock(shared->pads_mutex);
      shared->pads[slot].reset();
    }
    retries.keep_listed(*listed);
    for (const u32 id : *listed) {
      bool known = false;
      for (const auto& p : pads) known = known || (p && p->id == id);
      if (known || !retries.ready(id, Clock::now())) continue;
      usize slot = PADS;
      for (usize i = 0; i < PADS; ++i) {
        if (!pads[i]) {
          slot = i;
          break;
        }
      }
      if (slot == PADS) return;
      const Gamepad gamepad = api.open_gamepad(id);
      if (gamepad == nullptr) {
        if (retries.failed(id, Clock::now())) {
          const std::string why = api.error();
          LARP_LOG(Warn, "gameinput", "host pads: SDL could not open a pad, will retry", log_arg("id", id),
                   log_arg("why", why));
        }
        continue;
      }
      retries.opened(id);
      Pad pad;
      pad.id = id;
      pad.gamepad = gamepad;
      pad.name = text(api.get_gamepad_name(gamepad));
      if (api.get_vendor_for_id != nullptr && api.get_product_for_id != nullptr) {
        pad.steam = native_steam(api.get_vendor_for_id(id), api.get_product_for_id(id));
      }
      pad.trackpad = pad.steam && api.num_touchpads != nullptr && api.touchpad_finger != nullptr &&
                     api.num_touchpads(gamepad) > kCameraTouchpad;
      LARP_LOG(Info, "gameinput", "host pads: connected", log_arg("slot", slot), log_arg("name", pad.name));
      if (pad.steam) {
        LARP_LOG(Info, "gameinput",
                 pad.trackpad ? "host pads: Steam Controller read natively; right trackpad turns the camera"
                              : "host pads: Steam Controller read natively; SDL gives no trackpads (SDL 3.4.2+ does)",
                 log_arg("slot", slot), log_arg("direct_camera", mousehook::active()),
                 log_arg("sens", trackpad_sens()));
      }
      pad.raw = read_raw(api, gamepad, pad.steam);
      const Raw raw = pad.raw;
      pads[slot] = std::move(pad);
      changes[slot] += 1;
      std::lock_guard lock(shared->pads_mutex);
      shared->pads[slot] = snapshot_of(raw, changes[slot]);
    }
  }

  /// The open pads' states into the snapshot.
  void read() {
    std::array<std::optional<Snapshot>, PADS> changed{};
    bool any = false;
    for (usize slot = 0; slot < PADS; ++slot) {
      if (!pads[slot]) continue;
      Pad& pad = *pads[slot];
      Raw raw = read_raw(api, pad.gamepad, pad.steam);
      if (pad.trackpad) trackpad(pad, raw);
      if (raw != pad.raw) {
        pad.raw = raw;
        changes[slot] += 1;
        changed[slot] = snapshot_of(raw, changes[slot]);
        any = true;
      }
    }
    if (any) {
      std::lock_guard lock(shared->pads_mutex);
      for (usize slot = 0; slot < PADS; ++slot) {
        if (changed[slot]) shared->pads[slot] = changed[slot];
      }
    }
  }

  /// The camera trackpad: a swipe turns the camera through the direct camera
  /// hook (mouse-like, 1:1) while the camera is live; elsewhere (menus, the
  /// map, no hook) a touch is a right stick, from the pad's centre, wherever
  /// the real stick is pushed less.
  void trackpad(Pad& pad, Raw& raw) {
    bool down = false;
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 0.0f;
    if (!api.touchpad_finger(pad.gamepad, kCameraTouchpad, 0, &down, &x, &y, &pressure)) down = false;
    const bool moved = down && pad.touch;
    const float dx = moved ? x - pad.touch_x : 0.0f;
    const float dy = moved ? y - pad.touch_y : 0.0f;
    pad.touch = down;
    pad.touch_x = x;
    pad.touch_y = y;
    if (!down) return;
    if (mousehook::active()) {
      // The weapon wheel's state, refreshed at most every 8 ms here (the
      // mouse's poll does it only with mouse and keyboard on).
      const auto now = Clock::now();
      if (now - wheel_checked >= std::chrono::milliseconds(8)) {
        wheel_checked = now;
        (void)mousehook::refresh_radial_wheel_cache();
      }
    }
    if (mousehook::active() && mousehook::camera_live()) {
      if (dx != 0.0f || dy != 0.0f) {
        const float k = kPadCounts * trackpad_sens();
        mousehook::add_pad_motion(dx * k, dy * k);
      }
      return;
    }
    const i16 sx = stick_axis((x - 0.5f) * 2.0f);
    const i16 sy = stick_axis((y - 0.5f) * 2.0f);  // SDL's y: down positive, as the stick's
    const auto mag = [](i16 a, i16 b) {
      const float fa = static_cast<float>(a);
      const float fb = static_cast<float>(b);
      return fa * fa + fb * fb;
    };
    if (mag(sx, sy) > mag(raw.axes[2], raw.axes[3])) {
      raw.axes[2] = sx;
      raw.axes[3] = sy;
    }
  }

  /// Sends the speeds the title asked for, and again those held (a request
  /// for an empty slot is dropped, as XInput's fails); 0, 0 stops.
  void rumble() {
    std::array<std::optional<Speeds>, PADS> asked{};
    {
      std::lock_guard lock(shared->rumble_mutex);
      asked = shared->rumble;
      shared->rumble = {};
    }
    for (usize slot = 0; slot < PADS; ++slot) {
      if (!pads[slot]) continue;
      Pad& pad = *pads[slot];
      std::optional<Speeds> speeds = asked[slot];
      if (!speeds && pad.rumble && Clock::now() - pad.rumble->second >= kRumbleResend) speeds = pad.rumble->first;
      if (!speeds) continue;
      const bool stop = speeds->first == 0 && speeds->second == 0;
      const bool sent = api.rumble_gamepad(pad.gamepad, speeds->first, speeds->second, stop ? 0 : kRumbleHoldMs);
      if (!sent && !rumble_refused) {
        rumble_refused = true;
        const std::string why = api.error();
        LARP_LOG(Warn, "gameinput", "host pads: SDL refused a rumble, the pad stays still", log_arg("slot", slot),
                 log_arg("why", why));
      }
      if (stop) {
        pad.rumble.reset();
      } else {
        pad.rumble = std::pair<Speeds, Clock::time_point>{*speeds, Clock::now()};
      }
    }
  }

  /// Closes the pads and stops SDL.
  void stop() {
    for (auto& pad : pads) {
      if (pad) api.close_gamepad(pad->gamepad);
      pad.reset();
    }
    api.quit();
  }
};

/// The thread that owns SDL: starts it, tells `ready` how it went, then
/// ticks for as long as the process runs.
void run(const std::shared_ptr<Started>& ready, const std::shared_ptr<Shared>& shared) {
  auto started = start_sdl();
  if (!started) {
    ready->send(std::unexpected(started.error()));
    return;
  }
  Thread thread_state;
  thread_state.api = started->first;
  thread_state.shared = shared.get();
  // The first poll sees the pads there are.
  thread_state.tick();
  if (!ready->send(std::expected<std::string, std::string>(std::move(started->second)))) {
    thread_state.stop();
    return;
  }
  for (;;) {
    std::this_thread::sleep_for(kTick);
    thread_state.tick();
  }
}

}  // namespace

PadState Raw::state() const noexcept {
  const auto stick = [](float v) {
    const float f = v / 32767.0f;
    return f < -1.0f ? -1.0f : (f > 1.0f ? 1.0f : f);
  };
  const auto trigger = [](float v) {
    const float f = v / 32767.0f;
    return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
  };
  const auto axis = [&](usize i) { return static_cast<float>(axes[i]); };
  PadState out;
  out.buttons = buttons;
  out.left_trigger = trigger(axis(4));
  out.right_trigger = trigger(axis(5));
  out.left_x = stick(axis(0));
  out.left_y = stick(-axis(1));
  out.right_x = stick(axis(2));
  out.right_y = stick(-axis(3));
  return out;
}

u32 Raw::down() const noexcept {
  return static_cast<u32>(host::xinput_buttons(buttons)) | (static_cast<u32>(axes[4] >= TRIGGER_DOWN) << 16) |
         (static_cast<u32>(axes[5] >= TRIGGER_DOWN) << 17);
}

std::expected<std::unique_ptr<Source>, std::string> start() {
  auto shared = std::make_shared<Shared>();
  auto ready = std::make_shared<Started>();
  std::thread([ready, shared] {
    thread::set_name("gameinput: sdl");
    run(ready, shared);
  }).detach();
  std::unique_lock lock(ready->mutex);
  if (!ready->cv.wait_for(lock, kStartWait, [&] { return ready->result.has_value(); })) {
    ready->abandoned = true;
    return std::unexpected(std::format("SDL's gamepads did not start within {} s", kStartWait.count()));
  }
  if (!*ready->result) return std::unexpected(ready->result->error());
  const std::string what = **ready->result;
  lock.unlock();
  LARP_LOG(Info, "gameinput", "host pads: from SDL", log_arg("source", what));
  return std::unique_ptr<Source>(std::make_unique<Sdl>(std::move(shared)));
}

}  // namespace larp::hle::gameinput::sdl
