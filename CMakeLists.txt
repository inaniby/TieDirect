# TieDirect 第 1 阶段根构建入口（D 路 / CLI 组维护，W10–W14）
#
# 构建：CMake 3.28 + C++17，-Wall -Wextra -Werror，0 警告。
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
#   ctest --test-dir build
#
# 说明（落地期措施，见 stage1/STAGE1-REPORT.md 偏差登记 D-ROOT-1）：
# 第 1 阶段各 lanes 分批落盘，src/* 子目录在协调员汇总前可能尚未全部
# 存在；add_subdirectory 一律按 EXISTS 条件挂接，已落盘的目录正常编，
# 未落盘的目录在配置期打印一行提示、跳过。全部 lanes 落盘后，这些条件
# 守卫可去掉（行为不变，只是少了提示行）。tiecc 可执行文件由 src/cli
# 定义；各模块以静态库目标（tiedirect_<模块>）提供，cli 按 TARGET 是否
# 存在决定链接（见 src/cli/CMakeLists.txt）。
cmake_minimum_required(VERSION 3.28)
project(TieDirect VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Werror)

# --version 里的 git 短哈希：配置期取，取不到（非 git 检出）则为 unknown。
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE TIECC_GIT_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
endif()
if(NOT TIECC_GIT_HASH)
  set(TIECC_GIT_HASH "unknown")
endif()

enable_testing()

# 全部 src/* 子目录（设计 STAGE1-DESIGN.md §1.1 目录树）。条件挂接见文件头说明。
foreach(_mod common lexer parser sema hir ir backend-aarch64 backend-dex binding manifest packaging cli)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/${_mod}/CMakeLists.txt)
    add_subdirectory(src/${_mod})
  else()
    message(STATUS "TieDirect: src/${_mod} 尚未落盘，跳过（第 1 阶段分批落地）")
  endif()
endforeach()

# 各模块测试：tests/<模块>/run_tests.py 由 CTest 注册（存在才注册）。
# 聚合入口 tests/run_all.py 汇总全部模块的通过数。
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/run_tests.py AND TARGET tiecc)
  add_test(NAME cli
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli/run_tests.py
            $<TARGET_FILE:tiecc>)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run_e2e.py AND TARGET tiecc)
  add_test(NAME e2e
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run_e2e.py
            $<TARGET_FILE:tiecc>)
endif()
