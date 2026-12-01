# 静态库 tiedirect_lexer：词法器 + 关键字注册表（设计 §1.2.2）。
# 依赖 common（第 0 层），不依赖 parser。

add_library(tiedirect_lexer STATIC
  keywords.cpp
  lexer.cpp
)

target_include_directories(tiedirect_lexer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(tiedirect_lexer PUBLIC tiedirect_common)
target_compile_features(tiedirect_lexer PUBLIC cxx_std_17)
target_compile_options(tiedirect_lexer PRIVATE -Wall -Wextra -Werror)
