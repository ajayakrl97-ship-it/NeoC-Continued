// Neo RR (rr/0338): Darner post-processing strips (LARP_DEPTH_OF_FIELD, LARP_VIGNETTE,
// LARP_DARK_EDGES, LARP_HEAT_HAZE = 0 or off). Port of crates/larp-shader/src/emit/postfx.rs.
#pragma once

#include <span>

#include "larp/core/base.h"
#include "larp/shader/native.h"

namespace larp::shader::emit::postfx {

struct Strips {
  bool vignette = false;
  bool gradient = false;
  bool dof = false;
  bool heat_haze = false;

  [[nodiscard]] constexpr bool any() const noexcept { return vignette || gradient || dof || heat_haze; }
  friend constexpr bool operator==(const Strips&, const Strips&) = default;
};

class Entered {
 public:
  explicit Entered(Strips strips) noexcept;
  ~Entered();
  Entered(const Entered&) = delete;
  Entered& operator=(const Entered&) = delete;

 private:
  Strips before_;
};

template <class F>
auto with_postfx_strips(Strips strips, F&& f) {
  const Entered guard(strips);
  return f();
}

// Applies the thread-local strips to `native.code` before translation.
void apply(NativeProgram& native);

// Returns which of `asked` actually match the program in `container`.
[[nodiscard]] Strips postfx_strips_for(std::span<const u8> container, Strips asked);

}  // namespace larp::shader::emit::postfx
