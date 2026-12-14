// An ini file kept as its lines (options.ini, settings.ini, launcher.ini): `key = value` lines, `[section]`
// headers, `;` or `#` comments. A value that is set replaces the value on its one line and nothing else:
// every comment, blank line, unknown key, line end and the signature at the start stay byte for byte.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "util.h"

namespace larp::launcher {

class Ini {
 public:
  // One `key = value` line: its number from 1, the key and the value as written (trimmed, without an
  // inline comment), and the section it is under (empty before the first header).
  struct Entry {
    usize line = 0;
    std::string key;
    std::string value;
    std::string section;
  };

  [[nodiscard]] static Ini parse(std::string_view text);
  [[nodiscard]] std::string text() const;
  [[nodiscard]] bool empty() const noexcept { return lines_.empty(); }

  [[nodiscard]] std::vector<Entry> entries() const;
  // Lines with text that are no entry, comment or header: their numbers from 1.
  [[nodiscard]] std::vector<usize> strays() const;
  // The value of the key's last line (keys compare without regard to case).
  [[nodiscard]] std::optional<std::string> get(std::string_view key) const;
  // The line's text without its end.
  [[nodiscard]] std::string_view line(usize number) const;

  // Puts `value` on the key's last line, keeping what is around it. False when the file has no such key.
  bool set(std::string_view key, std::string_view value);
  // `key = value` as a new line: at the end of `section` when the file has it, else at the end of the file.
  void append(std::string_view key, std::string_view value, std::string_view section = {});
  // set, or append when the key is not there.
  void put(std::string_view key, std::string_view value, std::string_view section = {});

  // The comment lines right above the key's last line, without their `;` or `#`, top to bottom.
  [[nodiscard]] std::vector<std::string> comments_above(std::string_view key) const;

 private:
  struct Line {
    std::string text;
    std::string end;  // "\r\n", "\n" or "" (the last line of a file that does not end in one)
  };
  [[nodiscard]] std::optional<usize> last_of(std::string_view key) const;
  [[nodiscard]] std::string_view line_end() const;

  bool bom_ = false;
  std::vector<Line> lines_;
};

}  // namespace larp::launcher
