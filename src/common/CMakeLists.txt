# 静态库 tiedirect_common：全编译器共用的值类型与工具，不依赖任何
# src/ 子目录（设计 §1.3 依赖图第 0 层）。
# 头文件以 src/ 为根按模块前缀引用，如 "common/diagnostics.h"。

add_library(tiedirect_common STATIC
  diagnostics.cpp
  source_table.cpp
  utf8.cpp
  crypto.cpp
)

target_include_directories(tiedirect_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(tiedirect_common PUBLIC cxx_std_17)
target_compile_options(tiedirect_common PRIVATE -Wall -Wextra -Werror)
