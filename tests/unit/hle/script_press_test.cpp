#include <chrono>
#include "check.h"
#include "larp/hle/modules/gameinput/script.h"
using namespace larp;
using namespace larp::hle::gameinput;
using namespace std::chrono;
TEST(input_script_overlapping_presses_keep_button_held) {
  script::Script input;
  const auto start = input.started;
  input.pending = *script::parse("0s press A 1000\n0.5s press A 1000\n");
  input.advance(start, 0);
  CHECK((input.buttons & A) != 0);
  input.advance(start + milliseconds(500), 0);
  input.advance(start + milliseconds(1000), 0);
  CHECK((input.buttons & A) != 0);
  input.advance(start + milliseconds(1499), 0);
  CHECK((input.buttons & A) != 0);
  input.advance(start + milliseconds(1500), 0);
  CHECK((input.buttons & A) == 0);
  CHECK(input.releases.empty());
}
