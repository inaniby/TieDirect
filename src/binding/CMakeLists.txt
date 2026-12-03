# src/binding/ — jar/aar reader + binding table + .d.t validation.
# Static library tiedirect_binding. Depends only on common (design §1.3).
# The root CMakeLists.txt (D route) adds this directory; this file also
# works standalone: cmake -S . -B build && cmake --build build.
cmake_minimum_required(VERSION 3.16)

add_library(tiedirect_binding STATIC
  hash_util.cpp
  zip_reader.cpp
  descriptor.cpp
  class_file.cpp
  binding_table.cpp
  carrier_classes.cpp
  r_table.cpp
  resource_pool.cpp
  dt_parser.cpp
  dt_validator.cpp
  dependency.cpp
  android_jar.cpp
)

target_include_directories(tiedirect_binding PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_compile_features(tiedirect_binding PUBLIC cxx_std_17)
target_compile_options(tiedirect_binding PRIVATE -Wall -Wextra -Werror)
