# AArch64 native backend (STAGE1-DESIGN.md §1.2.7, §4).
# Static library tiedirect_backend_aarch64. Depends only on ir, binding
# (read-only queries) and common, per the §1.3 dependency table.
add_library(tiedirect_backend_aarch64 STATIC
  aarch64_backend.cpp
  calling_convention.cpp
  dwarf.cpp
  elf_writer.cpp
  isel.cpp
  jni_calls.cpp
  regalloc.cpp
)

target_include_directories(tiedirect_backend_aarch64 PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)

# Link the dependency targets when they have landed; the root
# CMakeLists.txt guards add_subdirectory the same way, so a missing
# target here only means "that lane has not landed yet".
foreach(_dep tiedirect_ir tiedirect_binding tiedirect_common)
  if(TARGET ${_dep})
    target_link_libraries(tiedirect_backend_aarch64 PUBLIC ${_dep})
  endif()
endforeach()
