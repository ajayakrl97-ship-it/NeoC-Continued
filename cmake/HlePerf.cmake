# larp_hle_bench (tools/larp_hle_bench.cpp): micro-benchmarks of the runtime's own optimisations, each with its
# switch off and on (larp/hle/perf_switch.h; design/HYBRID.md, "Performance switches of the C++ runtime"). In
# the style of larp_bench: a tool of its own, nothing of it in larp.exe, built only when asked for
# (`cmake --build <dir> --target larp_hle_bench`).
if(WIN32)
  add_executable(larp_hle_bench EXCLUDE_FROM_ALL tools/larp_hle_bench.cpp)
  target_link_libraries(larp_hle_bench PRIVATE larp_formats larp_hle larp_gpu larp_shader larp_pipeline larp_core)
endif()
