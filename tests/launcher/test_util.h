// Helpers of the launcher's tests: the fixtures folder and a folder of the test's own to write in.
#pragma once

#include <string>
#include <string_view>

#include "util.h"

namespace test {

// A file of tests/launcher/fixtures, whole; empty when it cannot be read.
[[nodiscard]] std::string fixture(std::string_view name);
[[nodiscard]] larp::launcher::Path fixture_path(std::string_view name);

// A new, empty folder under the temporary folder, removed with what is in it when the object goes. The
// name has blanks and letters outside ASCII in it: every path of the tests goes through them.
class Folder {
 public:
  explicit Folder(std::string_view name);
  ~Folder();
  Folder(const Folder&) = delete;
  Folder& operator=(const Folder&) = delete;
  [[nodiscard]] const larp::launcher::Path& path() const noexcept { return path_; }

 private:
  larp::launcher::Path path_;
};

void put(const larp::launcher::Path& file, std::string_view text);
[[nodiscard]] std::string get(const larp::launcher::Path& file);

}  // namespace test
