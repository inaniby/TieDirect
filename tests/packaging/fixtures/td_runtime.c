// Minimal runtime fixture for linker tests (stands in for
// src/runtime/td_runtime.c, which the B route owns).
// D-INT-24: td_print calls strlen so the linked .so has a real libc
// reference — that is what makes the host-gcc product a genuine
// glibc .so (DT_NEEDED libc.so.6 + VERNEED GLIBC_2.17) for the
// detector regression checks, and the NDK product a bionic one.
#include <string.h>

int td_print(const char* text) {
  return (int)strlen(text);
}
