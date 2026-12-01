# src/hir/CMakeLists.txt -- HIR desugaring (A2 route).
# Static library tiedirect_hir. C++17, -Wall -Wextra -Werror, 0 warnings.
add_library(tiedirect_hir STATIC
  desugar.cpp
  hir_builder.cpp
  hir_printer.cpp
)
target_include_directories(tiedirect_hir PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(tiedirect_hir PUBLIC tiedirect_sema)
target_compile_features(tiedirect_hir PUBLIC cxx_std_17)
target_compile_options(tiedirect_hir PRIVATE -Wall -Wextra -Werror)
