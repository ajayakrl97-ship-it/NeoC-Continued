// Texts and paths as the release's mods.rs and host_name.rs handle them (Rust's `OsStr`, `Path` and `str`),
// over UTF-16: what the ports need to give the same order, the same names and the same lines.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "larp/core/base.h"

namespace larp::app::mods::text {

// Whether `v` is Unicode (no surrogate without its pair): what `std::env::var` takes.
[[nodiscard]] bool well_formed(std::wstring_view v) noexcept;

// `str::trim`: without the white space (Unicode's White_Space) at both ends.
[[nodiscard]] std::wstring_view trimmed(std::wstring_view v) noexcept;

// `to_string_lossy` / `Path::display`: UTF-8, U+FFFD for a surrogate without its pair.
[[nodiscard]] std::string lossy(std::wstring_view v);

// The bytes Rust keeps an `OsStr` in (UTF-8, a surrogate without its pair as three bytes of its own): the
// order of two names is the order of these.
[[nodiscard]] std::string os_bytes(std::wstring_view v);

// `to_ascii_lowercase`.
[[nodiscard]] std::string ascii_lower(std::string_view v);

// `Path::file_name`: the last part of a path; none for an empty path, a root, or one that ends in `..`.
[[nodiscard]] std::optional<std::wstring_view> file_name(std::wstring_view path) noexcept;

// `Path::extension` of a path's file name: what follows its last dot; none without a dot, or when the
// only dot is the first character.
[[nodiscard]] std::optional<std::wstring_view> extension(std::wstring_view path) noexcept;

// `Path::file_stem`, lossy: the file name without its extension; empty without a file name.
[[nodiscard]] std::string file_stem(std::wstring_view path);

// `Path::parent`: the path without its last part; none for a root (`C:\`, `\\server\share\`) and for an
// empty path. A bare file name's parent is the empty path.
[[nodiscard]] std::optional<std::wstring> parent(std::wstring_view path);

// `Path::join` with a plain name: `base`, a separator where one is needed, `name`.
[[nodiscard]] std::wstring join(std::wstring_view base, std::wstring_view name);

// `Path`'s order: part by part, each by its `os_bytes`. Less than, equal or greater: -1, 0, 1.
[[nodiscard]] int compare_paths(std::wstring_view a, std::wstring_view b);

}  // namespace larp::app::mods::text
