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
  apk_verify.cpp
  packaging.cpp
)
target_include_directories(tiedirect_packaging PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_features(tiedirect_packaging PUBLIC cxx_std_17)
target_compile_options(tiedirect_packaging PRIVATE -Wall -Wextra -Werror)
target_link_libraries(tiedirect_packaging PUBLIC tiedirect_manifest)
