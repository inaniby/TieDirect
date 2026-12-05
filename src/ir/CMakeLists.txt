# src/ir/CMakeLists.txt -- IR (A2 route).
# Static library tiedirect_ir. C++17, -Wall -Wextra -Werror, 0 warnings.
add_library(tiedirect_ir STATIC
  ir.cpp
  ir_builder.cpp
  ir_printer.cpp
  ir_verify.cpp
)
target_include_directories(tiedirect_ir PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(tiedirect_ir PUBLIC tiedirect_hir tiedirect_binding)
target_compile_features(tiedirect_ir PUBLIC cxx_std_17)
target_compile_options(tiedirect_ir PRIVATE -Wall -Wextra -Werror)
