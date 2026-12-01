# src/manifest/ — Manifest declaration table + AXML generation + checks.
# Static library tiedirect_manifest. Depends on binding (R.txt / resource
# queries) and common (design §1.3). The root CMakeLists.txt (D route)
# adds this directory; this file also works standalone.
cmake_minimum_required(VERSION 3.16)

# Embed capabilities.def as a C string literal (single source of truth).
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/capabilities.def _CAP_DEF_TEXT)
string(REPLACE "\\" "\\\\" _CAP_DEF_ESCAPED "${_CAP_DEF_TEXT}")
string(REPLACE "\"" "\\\"" _CAP_DEF_ESCAPED "${_CAP_DEF_ESCAPED}")
string(REPLACE "\n" "\\n\"\n\"" _CAP_DEF_ESCAPED "${_CAP_DEF_ESCAPED}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/capabilities_data.h
  "static const char kCapabilitiesDefText[] =\n\"${_CAP_DEF_ESCAPED}\";\n")

add_library(tiedirect_manifest STATIC
  capabilities.cpp
  axml.cpp
  manifest_gen.cpp
  manifest_check.cpp
)

target_include_directories(tiedirect_manifest PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/..
  ${CMAKE_CURRENT_BINARY_DIR}
)

target_link_libraries(tiedirect_manifest PUBLIC tiedirect_binding)

target_compile_features(tiedirect_manifest PUBLIC cxx_std_17)
target_compile_options(tiedirect_manifest PRIVATE -Wall -Wextra -Werror)
