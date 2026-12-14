# Neo's patch queue for the Rust GPU layer (patches/rust, design/HYBRID.md "Neo's changes on top of the
# released Rust").
#
# The checkout of the released source (third_party/larp, or <build root>/rel-src, amd-src) is never
# edited. When the flavor has patches, the layer is built from a COPY of that source with the patches
# applied:
#   <build root>/ffi-src-<flavor>     the copy (`git archive HEAD` of the checkout: the committed files only)
#   <build root>/ffi-src-<flavor>/.larp-patched   its key: the source's commit and a hash of the series
# The copy is made again only when the key changes (another commit, a patch added, removed or edited).
# Each patch is tried with `git apply --check` first; one that does not apply stops the configure step
# with git's message, and no half-patched copy is ever built (the key is written last).
#
#   patches/rust/series.<flavor>   the patches of a flavor (release, amd), in order: one path a line,
#                                  relative to patches/rust; `#` starts a comment
#   patches/rust/series.<flavor>-open-extra   applied after it, only with -DLARP_NEO_OPEN_EXTRA=ON
#   patches/rust/common/           patches that apply to both lines
#   patches/rust/release/, amd/    patches for one line only
#
# Every patch starts with a header (patches/rust/README.md); a patch without one is refused. A patch that
# touches a file the shader cache's key hashes (crates/larp-shader/src, larp-gpu's shader_cache.rs) is
# refused unless its header says `Cache: FULL`: such a patch makes every user's shader cache compile again.
#
# -DLARP_RUST_PATCHES=OFF builds the released source as it is.

option(LARP_RUST_PATCHES "build the Rust GPU layer from a copy of its source with patches/rust applied" ON)
# Open upstream changes whose code runs on the default path even with their switch off
# (patches/rust/series.<flavor>-open-extra). Never on in a release: a build for measuring them.
option(LARP_NEO_OPEN_EXTRA "also apply patches/rust/series.<flavor>-open-extra (unmerged upstream code on the default path)" OFF)

# The header fields every patch has.
set(LARP_RUST_PATCH_FIELDS Purpose Roadmap Switch Quality Cache Measured)

# larp_rust_patched_source(<checkout> <flavor> <out variable> <out stamp variable>)
# Sets <out variable> to the folder to build from: the checkout itself when the flavor has no patches (or
# LARP_RUST_PATCHES is off), else the patched copy. <out stamp variable>: the copy's key file, or empty.
function(larp_rust_patched_source checkout flavor out_dir out_stamp)
  set(${out_dir} "${checkout}" PARENT_SCOPE)
  set(${out_stamp} "" PARENT_SCOPE)
  set(queue "${PROJECT_SOURCE_DIR}/patches/rust")
  set(series "${queue}/series.${flavor}")
  if(NOT LARP_RUST_PATCHES)
    message(STATUS "LARP_RUST_PATCHES: off, the ${flavor} source is built as released")
    return()
  endif()
  if(NOT EXISTS "${series}")
    return()
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${series}")
  file(STRINGS "${series}" lines)
  # The opt-in series follows the flavor's own (LARP_NEO_OPEN_EXTRA; a flavor without one has none).
  set(extra "${queue}/series.${flavor}-open-extra")
  if(LARP_NEO_OPEN_EXTRA AND EXISTS "${extra}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extra}")
    file(STRINGS "${extra}" extra_lines)
    list(APPEND lines ${extra_lines})
    message(STATUS "LARP_NEO_OPEN_EXTRA: patches/rust/series.${flavor}-open-extra is applied too (not a release build)")
  endif()
  set(patches "")
  foreach(line IN LISTS lines)
    string(REGEX REPLACE "#.*$" "" line "${line}")
    string(STRIP "${line}" line)
    if(NOT line STREQUAL "")
      if(NOT EXISTS "${queue}/${line}")
        message(FATAL_ERROR "patches/rust/series.${flavor}: no patch ${line}")
      endif()
      list(APPEND patches "${line}")
    endif()
  endforeach()
  if(NOT patches)
    return()
  endif()

  find_package(Git QUIET)
  if(NOT GIT_FOUND)
    message(FATAL_ERROR "patches/rust: git is needed to apply the ${flavor} patches (or -DLARP_RUST_PATCHES=OFF)")
  endif()

  # The key: the checkout's commit, the series and every patch's bytes.
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${checkout}" rev-parse HEAD
                  OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE no_git)
  if(no_git)
    set(commit "no-git")
  endif()
  file(SHA256 "${series}" hashes)
  foreach(patch IN LISTS patches)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${queue}/${patch}")
    file(SHA256 "${queue}/${patch}" hash)
    string(APPEND hashes " ${patch}=${hash}")
    # The header and the cache rule, before anything is copied.
    file(READ "${queue}/${patch}" text)
    string(FIND "${text}" "\ndiff --git " diff_at)
    if(diff_at LESS 0)
      message(FATAL_ERROR "patches/rust/${patch}: no `diff --git` in it")
    endif()
    string(SUBSTRING "${text}" 0 ${diff_at} header)
    foreach(field IN LISTS LARP_RUST_PATCH_FIELDS)
      if(NOT header MATCHES "(^|\n)${field}: *[^\n ]")
        message(FATAL_ERROR "patches/rust/${patch}: its header has no `${field}:` line (patches/rust/README.md)")
      endif()
    endforeach()
    if(text MATCHES "\ndiff --git a/(crates/larp-shader/src/|crates/larp-gpu/src/shader_cache\\.rs)"
       AND NOT header MATCHES "(^|\n)Cache: *FULL")
      message(FATAL_ERROR
        "patches/rust/${patch}: it changes a file the shader cache's key hashes (crates/larp-shader/src or "
        "larp-gpu's shader_cache.rs), so every user's shaders compile again; its header must say `Cache: FULL`")
    endif()
  endforeach()
  string(SHA256 series_hash "${hashes}")
  set(key "${commit} ${series_hash}")

  get_filename_component(root "${CMAKE_BINARY_DIR}/.." ABSOLUTE)
  set(copy "${root}/ffi-src-${flavor}")
  set(stamp "${copy}/.larp-patched")
  set(${out_dir} "${copy}" PARENT_SCOPE)
  set(${out_stamp} "${stamp}" PARENT_SCOPE)
  list(LENGTH patches count)
  if(EXISTS "${stamp}")
    file(READ "${stamp}" have)
    if(have STREQUAL key)
      message(STATUS "patches/rust: ${count} patches on the ${flavor} source, the copy is up to date (${copy})")
      return()
    endif()
  endif()

  message(STATUS "patches/rust: copying the ${flavor} source (${commit}) to ${copy} and applying ${count} patches")
  file(REMOVE_RECURSE "${copy}")
  file(MAKE_DIRECTORY "${copy}")
  if(no_git)
    # Not a checkout (a source archive): the files as they are, without build output.
    file(COPY "${checkout}/" DESTINATION "${copy}" PATTERN "target" EXCLUDE PATTERN ".git" EXCLUDE)
  else()
    # The committed files only, with the line ends of the commit (the shader cache's key hashes sources).
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${checkout}" -c core.autocrlf=false archive --format=tar
                            -o "${copy}.tar" HEAD
                    RESULT_VARIABLE failed ERROR_VARIABLE said)
    if(failed)
      message(FATAL_ERROR "patches/rust: `git archive` of ${checkout} failed: ${said}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${copy}.tar" WORKING_DIRECTORY "${copy}"
                    RESULT_VARIABLE failed ERROR_VARIABLE said)
    file(REMOVE "${copy}.tar")
    if(failed)
      message(FATAL_ERROR "patches/rust: unpacking the copy of ${checkout} failed: ${said}")
    endif()
  endif()
  # git looks for no repository above the copy (a build folder inside a checkout): the patches' paths are
  # then taken from the copy's own folder.
  set(git_apply "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${root}" "${GIT_EXECUTABLE}"
                -c core.autocrlf=false -c core.safecrlf=false apply --whitespace=nowarn)
  foreach(patch IN LISTS patches)
    execute_process(COMMAND ${git_apply} --check "${queue}/${patch}" WORKING_DIRECTORY "${copy}"
                    RESULT_VARIABLE failed ERROR_VARIABLE said)
    if(failed)
      message(FATAL_ERROR
        "patches/rust: ${patch} does not apply to the ${flavor} source at ${commit} "
        "(after the patches before it in series.${flavor}). Nothing was built. git said:\n${said}")
    endif()
    execute_process(COMMAND ${git_apply} "${queue}/${patch}" WORKING_DIRECTORY "${copy}"
                    RESULT_VARIABLE failed ERROR_VARIABLE said)
    if(failed)
      message(FATAL_ERROR "patches/rust: applying ${patch} to ${copy} failed: ${said}")
    endif()
    message(STATUS "patches/rust:   ${patch}")
  endforeach()
  file(WRITE "${stamp}" "${key}")
endfunction()
