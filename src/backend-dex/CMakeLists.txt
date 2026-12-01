# Direct DEX backend (STAGE1-DESIGN.md §1.2.8). Stage 1 is only the
# stub (dex_stub.cpp): emit_dex() reports TD-N-401. The real emitter
# lands in stage 2.
add_library(tiedirect_backend_dex STATIC
  dex_stub.cpp
)

target_include_directories(tiedirect_backend_dex PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)

foreach(_dep tiedirect_ir tiedirect_binding tiedirect_common)
  if(TARGET ${_dep})
    target_link_libraries(tiedirect_backend_dex PUBLIC ${_dep})
  endif()
endforeach()
