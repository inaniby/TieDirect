# src/sema/CMakeLists.txt -- semantic analysis (A2 route).
# Static library tiedirect_sema. C++17, -Wall -Wextra -Werror, 0 warnings.
# Depends on the real common/parser/binding/manifest targets (the
# provisional ast.h / binding_table.h placeholders were deleted at
# integration; sema now includes parser/ast.h, binding/binding_table.h
# and manifest/manifest_decl.h).
add_library(tiedirect_sema STATIC
  types.cpp
  symbol_table.cpp
  conversions.cpp
  generics.cpp
  type_checker.cpp
  code_b_resolve.cpp
  manifest_collect.cpp
  language_mode.cpp
  sema.cpp
)
target_include_directories(tiedirect_sema PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(tiedirect_sema PUBLIC tiedirect_common tiedirect_parser
                      tiedirect_binding tiedirect_manifest)
target_compile_features(tiedirect_sema PUBLIC cxx_std_17)
target_compile_options(tiedirect_sema PRIVATE -Wall -Wextra -Werror)
