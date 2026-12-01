# src/cli/CMakeLists.txt — tiecc 可执行文件（D 路 / CLI 组维护）。
#
# tiecc 由本目录的全部 .cpp 编出；上游段的实现以静态库目标提供时按
# 目标名 tiedirect_<模块> 链接（common、lexer、parser、sema、hir、ir、
# backend-aarch64、backend-dex、binding、manifest、packaging）。
# 各模块落盘后请按此约定命名库目标；目标不存在时此处跳过链接并在配置期
# 打印提示（driver.cpp 的管线守卫会让 build 走 CLI-090，直到目标齐全）。
add_executable(tiecc
  main.cpp
  options.cpp
  driver.cpp
  cmd_new.cpp
  cmd_build.cpp
  cmd_diagnose.cpp
  cmd_complete.cpp
  cmd_verify_apk.cpp
)

target_compile_definitions(tiecc PRIVATE TIECC_GIT_HASH="${TIECC_GIT_HASH}")

# zlib（可选）：有则 verify-apk 可解压 DEFLATED 条目做全量摘要/CRC 校验；
# 无则 DEFLATED 条目跳过并明示 skip，不阻塞构建。
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
  target_compile_definitions(tiecc PRIVATE TIECC_HAVE_ZLIB=1)
  target_link_libraries(tiecc PRIVATE ZLIB::ZLIB)
  message(STATUS "TieDirect: tiecc 编入 zlib（verify-apk 全量校验）")
else()
  message(STATUS "TieDirect: 未找到 zlib，tiecc 不编入 zlib（verify-apk 对 DEFLATED 条目跳过摘要/CRC 校验）")
endif()

# 上游段库目标（存在才链）。目标名约定为 tiedirect_<模块>，其中
# backend-aarch64 / backend-dex 的目标名用下划线（tiedirect_backend_aarch64、
# tiedirect_backend_dex），因其 CMakeLists 如此命名。
set(_tiecc_link_targets
  tiedirect_common tiedirect_lexer tiedirect_parser tiedirect_sema
  tiedirect_hir tiedirect_ir tiedirect_backend_aarch64 tiedirect_backend_dex
  tiedirect_binding tiedirect_manifest tiedirect_packaging)
foreach(_tgt IN LISTS _tiecc_link_targets)
  if(TARGET ${_tgt})
    target_link_libraries(tiecc PRIVATE ${_tgt})
    message(STATUS "TieDirect: tiecc 链接 ${_tgt}")
  endif()
endforeach()

# 管线完整性提示：头文件已落盘但库目标未命名的，点出来（不是错误）。
foreach(_mod lexer parser sema hir ir backend-aarch64 binding manifest packaging)
  string(REPLACE "-" "_" _tgt "tiedirect_${_mod}")
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../${_mod}/CMakeLists.txt AND NOT TARGET ${_tgt})
    message(STATUS "TieDirect: src/${_mod} 已落盘但未提供 ${_tgt} 目标，tiecc 暂不链接它")
  endif()
endforeach()
