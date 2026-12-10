# tiedirect_packaging — APK assembly: linker, ZIP, signer, verifier.
# Depends on tiedirect_manifest (manifest_decl, AXML, checks) and
# common. No dependency on backend-aarch64 yet: artifact.h defines
# ObjectFile/SharedLibrary locally (see DEVIATIONS.md D-C9); the
# backend link is added when the backend lands.
add_library(tiedirect_packaging STATIC
  hash_util.cpp
  bignum.cpp
  signer.cpp
  zip_writer.cpp
  linker.cpp
  elf_reader.cpp
  self_linker.cpp
  so_writer.cpp
  gc.cpp
  apk_verify.cpp
  packaging.cpp
  png_encode.cpp
  png_decode.cpp  # D-INT-121 I-5: 自定义图标母版解码
  icon_gen.cpp
  arsc_writer.cpp
)
target_include_directories(tiedirect_packaging PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_features(tiedirect_packaging PUBLIC cxx_std_17)
target_compile_options(tiedirect_packaging PRIVATE -Wall -Wextra -Werror)
target_link_libraries(tiedirect_packaging PUBLIC tiedirect_manifest)

# V-S7 calls the independent DEX verifier (backend-dex). No cycle:
# backend-dex links ir/binding/common, never packaging.
if(TARGET tiedirect_backend_dex)
  target_link_libraries(tiedirect_packaging PUBLIC tiedirect_backend_dex)
endif()

# zlib（可选）：有则 verify-apk 可解压真压缩的 DEFLATED 条目（外部 APK
# 与 CLI 夹具的 AXML 均属此类）；无则退回 stored 块解压，解不开的条目
# 在 verify 里记 skip 而非 FAIL（沿用旧 CLI 的口径，见 zip_writer.h）。
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
  target_compile_definitions(tiedirect_packaging PRIVATE TIECC_HAVE_ZLIB=1)
  target_link_libraries(tiedirect_packaging PUBLIC ZLIB::ZLIB)
  message(STATUS "TieDirect: tiedirect_packaging 编入 zlib（verify-apk 全量校验）")
else()
  message(STATUS "TieDirect: 未找到 zlib，tiedirect_packaging 不编入 zlib（verify-apk 对真压缩 DEFLATED 条目记 skip）")
endif()
