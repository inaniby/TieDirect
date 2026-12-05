# Direct DEX backend (STAGE1-DESIGN.md §1.2.8; stage 2 real implementation,
# STAGE2-DESIGN.md §1.2.1): driver + emitter + independent verifier +
# debug_info + carrier templates. The stage-1 stub (dex_stub.cpp,
# TD-N-401) is replaced by dex_backend.cpp.
add_library(tiedirect_backend_dex STATIC
  dex_backend.cpp
  dex_emit.cpp
  dex_verify.cpp
  dex_debug.cpp
  carrier_templates.cpp
  synth_classes.cpp
  ir_to_dalvik.cpp
  multidex.cpp
  dex_cache.cpp
)

target_include_directories(tiedirect_backend_dex PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)

foreach(_dep tiedirect_ir tiedirect_binding tiedirect_common)
  if(TARGET ${_dep})
    target_link_libraries(tiedirect_backend_dex PUBLIC ${_dep})
  endif()
endforeach()
