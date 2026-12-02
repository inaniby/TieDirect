# 静态库 tiedirect_parser：解析器 + AST + @code 方案 A 解析器
# + AST 文本倾印（设计 §1.2.3）。
# 依赖 lexer 与 common；不依赖 sema / binding（解析期不做名字解析）。

add_library(tiedirect_parser STATIC
  parser.cpp
  ast_printer.cpp
  code_a.cpp
)

target_include_directories(tiedirect_parser PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(tiedirect_parser PUBLIC tiedirect_lexer tiedirect_common)
target_compile_features(tiedirect_parser PUBLIC cxx_std_17)
target_compile_options(tiedirect_parser PRIVATE -Wall -Wextra -Werror)
