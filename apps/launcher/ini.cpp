#include "ini.h"

namespace larp::launcher {

namespace {

// Where a line's inline comment starts; the line's length when it has none.
usize comment_at(std::string_view line) noexcept {
  const usize at = line.find_first_of(";#");
  return at == std::string_view::npos ? line.size() : at;
}

struct Parts {
  bool entry = false;
  bool header = false;
  bool text = false;  // anything but blanks before the comment
  std::string_view key;
  std::string_view value;
  usize value_from = 0;  // where the value starts in the line
  usize value_to = 0;    // and ends
};

Parts parts_of(std::string_view line) noexcept {
  Parts p;
  const std::string_view body = line.substr(0, comment_at(line));
  const std::string_view t = trim(body);
  if (t.empty()) return p;
  p.text = true;
  if (t.front() == '[' && t.back() == ']') {
    p.header = true;
    p.key = trim(t.substr(1, t.size() - 2));
    return p;
  }
  const usize eq = body.find('=');
  if (eq == std::string_view::npos) return p;
  p.key = trim(body.substr(0, eq));
  if (p.key.empty()) return p;
  p.entry = true;
  const std::string_view after = body.substr(eq + 1);
  p.value = trim(after);
  if (p.value.empty()) {
    // An empty value: it goes right after the blanks that follow `=` (one blank when there is none).
    usize from = eq + 1;
    while (from < body.size() && (body[from] == ' ' || body[from] == '\t')) ++from;
    p.value_from = p.value_to = (from == eq + 1) ? eq + 1 : from;
  } else {
    p.value_from = static_cast<usize>(p.value.data() - line.data());
    p.value_to = p.value_from + p.value.size();
  }
  return p;
}

}  // namespace

Ini Ini::parse(std::string_view bytes) {
  Ini ini;
  if (bytes.starts_with("\xEF\xBB\xBF")) {
    ini.bom_ = true;
    bytes.remove_prefix(3);
  }
  while (!bytes.empty()) {
    const usize nl = bytes.find('\n');
    Line one;
    if (nl == std::string_view::npos) {
      one.text = std::string(bytes);
      bytes = {};
    } else {
      const bool cr = nl > 0 && bytes[nl - 1] == '\r';
      one.text = std::string(bytes.substr(0, cr ? nl - 1 : nl));
      one.end = cr ? "\r\n" : "\n";
      bytes.remove_prefix(nl + 1);
    }
    ini.lines_.push_back(std::move(one));
  }
  return ini;
}

std::string Ini::text() const {
  std::string out;
  if (bom_) out = "\xEF\xBB\xBF";
  for (const Line& one : lines_) {
    out += one.text;
    out += one.end;
  }
  return out;
}

std::vector<Ini::Entry> Ini::entries() const {
  std::vector<Entry> out;
  std::string section;
  for (usize i = 0; i < lines_.size(); ++i) {
    const Parts p = parts_of(lines_[i].text);
    if (p.header) section = std::string(p.key);
    if (p.entry) out.push_back({i + 1, std::string(p.key), std::string(p.value), section});
  }
  return out;
}

std::vector<usize> Ini::strays() const {
  std::vector<usize> out;
  for (usize i = 0; i < lines_.size(); ++i) {
    const Parts p = parts_of(lines_[i].text);
    if (p.text && !p.entry && !p.header) out.push_back(i + 1);
  }
  return out;
}

std::optional<usize> Ini::last_of(std::string_view key) const {
  for (usize i = lines_.size(); i > 0; --i) {
    const Parts p = parts_of(lines_[i - 1].text);
    if (p.entry && same_text(p.key, key)) return i - 1;
  }
  return std::nullopt;
}

std::optional<std::string> Ini::get(std::string_view key) const {
  const std::optional<usize> at = last_of(key);
  if (!at) return std::nullopt;
  return std::string(parts_of(lines_[*at].text).value);
}

std::string_view Ini::line(usize number) const {
  if (number == 0 || number > lines_.size()) return {};
  return lines_[number - 1].text;
}

bool Ini::set(std::string_view key, std::string_view value) {
  const std::optional<usize> at = last_of(key);
  if (!at) return false;
  std::string& row = lines_[*at].text;
  const Parts p = parts_of(row);
  std::string next = row.substr(0, p.value_from);
  // `key=` with nothing after it gets the blank the other lines have.
  if (p.value.empty() && !next.empty() && next.back() == '=') next += ' ';
  next += value;
  next += row.substr(p.value_to);
  row = std::move(next);
  return true;
}

std::string_view Ini::line_end() const {
  for (const Line& one : lines_)
    if (!one.end.empty()) return one.end;
  return "\r\n";
}

void Ini::append(std::string_view key, std::string_view value, std::string_view section) {
  const std::string end(line_end());
  Line added{std::string(key) + " = " + std::string(value), end};
  // The end of the section: before the next header, after the section's last line with text.
  usize at = lines_.size();
  bool found = section.empty();
  if (!section.empty()) {
    bool inside = false;
    usize last_text = 0;
    for (usize i = 0; i < lines_.size(); ++i) {
      const Parts p = parts_of(lines_[i].text);
      if (p.header) {
        if (inside) break;
        inside = same_text(p.key, section);
        if (inside) {
          found = true;
          last_text = i;
        }
      } else if (inside && (p.text || !trim(lines_[i].text).empty())) {
        last_text = i;
      }
    }
    if (found) at = last_text + 1;
  }
  if (!found) {
    // A section the file does not have goes at the end, after a blank line.
    if (!lines_.empty() && lines_.back().end.empty()) lines_.back().end = end;
    if (!lines_.empty()) lines_.push_back({std::string(), end});
    lines_.push_back({"[" + std::string(section) + "]", end});
    at = lines_.size();
  }
  if (at > 0 && lines_[at - 1].end.empty()) lines_[at - 1].end = end;
  lines_.insert(lines_.begin() + static_cast<std::ptrdiff_t>(at), std::move(added));
}

void Ini::put(std::string_view key, std::string_view value, std::string_view section) {
  if (!set(key, value)) append(key, value, section);
}

std::vector<std::string> Ini::comments_above(std::string_view key) const {
  std::vector<std::string> out;
  const std::optional<usize> at = last_of(key);
  if (!at) return out;
  for (usize i = *at; i > 0; --i) {
    const std::string_view t = trim(lines_[i - 1].text);
    if (t.empty() || (t.front() != ';' && t.front() != '#')) break;
    out.insert(out.begin(), std::string(trim(t.substr(1))));
  }
  return out;
}

}  // namespace larp::launcher
